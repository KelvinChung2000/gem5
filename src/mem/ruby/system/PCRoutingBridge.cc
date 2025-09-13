/*
 * Copyright (c) 2024 Multi-Cache Research Implementation
 * All rights reserved.
 *
 * PC-Routing Bridge Implementation
 * Acts as request router between CPU core and multiple Ruby sequencers
 */

#include "mem/ruby/system/PCRoutingBridge.hh"

#include "base/logging.hh"
#include "base/str.hh"
#include "base/trace.hh"
// #include "debug/RubySystem.hh"
#include "debug/RubyPCRoutingBridge.hh"
#include "mem/ruby/system/RubySystem.hh"
#include "mem/ruby/system/Sequencer.hh"

namespace gem5 {

PCRoutingBridge::PCRoutingBridge(const Params &p)
    : SimObject(p), cpuPort(name() + ".cpu_side_port", this),
      m_num_sequencers(p.num_sequencers), m_pc_routing_bits(p.pc_routing_bits),
      m_pc_hash_shift(p.pc_hash_shift),
      m_enable_pc_routing(p.enable_pc_routing),
      m_enable_routing_stats(p.enable_routing_stats),
      m_debug_pc_routing(p.debug_pc_routing) {

  // Validate parameters
  if (m_num_sequencers <= 0) {
    panic("Number of sequencers must be > 0, got %d", m_num_sequencers);
  }

  if (m_pc_routing_bits < 0 || m_pc_routing_bits >= 64) {
    panic("PC routing bits must be 0-63, got %d", m_pc_routing_bits);
  }

  // Calculate PC mask for routing
  if (m_pc_routing_bits == 0) {
    m_pc_mask = 0;
    warn("PC routing bits = 0, all requests will map to sequencer 0");
  } else {
    m_pc_mask = (1ULL << m_pc_routing_bits) - 1;

    // Check if mask covers all sequencers
    uint64_t max_hash = (1ULL << m_pc_routing_bits) - 1;
    if (max_hash < (m_num_sequencers - 1)) {
      warn("PC mask (0x%llx) may not cover all sequencers (%d)", m_pc_mask,
           m_num_sequencers);
    }
  }

  // Target sequencers will be connected via ports

  // Create sequencer-side ports
  sequencerPorts.resize(m_num_sequencers);
  for (int i = 0; i < m_num_sequencers; ++i) {
    sequencerPorts[i] = new SequencerSidePort(
        name() + csprintf(".sequencer_port[%d]", i), this, i);
  }

  // Initialize statistics counters
  m_total_requests = 0;
  m_pc_routing_requests = 0;
  m_fallback_requests = 0;

  // Initialize flow control
  outstandingRequests = 0;
  cpuSideBlocked = false;

  // Initialize sequencer access counts
  m_sequencer_access_counts.clear();
  for (int i = 0; i < m_num_sequencers; ++i) {
    m_sequencer_access_counts[i] = 0;
  }

  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge created with %d target sequencers",
          m_num_sequencers);
  DPRINTF(RubyPCRoutingBridge, "  PC routing bits: %d, mask: 0x%llx",
          m_pc_routing_bits, m_pc_mask);
}

PCRoutingBridge::~PCRoutingBridge() {
  for (auto port : sequencerPorts) {
    delete port;
  }
}

void PCRoutingBridge::init() {
  // Initialize parent
  SimObject::init();

  DPRINTF(RubyPCRoutingBridge, "PCRoutingBridge initialized as routing bridge");
}

Port &PCRoutingBridge::getPort(const std::string &if_name, PortID idx) {
  if (if_name == "cpu_side_port") {
    return cpuPort;
  } else if (if_name == "sequencer_side_ports") {
    if (idx >= sequencerPorts.size()) {
      panic("PCRoutingBridge::getPort: sequencer port index %d >= %d", idx,
            sequencerPorts.size());
    }
    return *sequencerPorts[idx];
  } else {
    return SimObject::getPort(if_name, idx);
  }
}

// Target sequencers are now connected via ports - no explicit add method needed

void PCRoutingBridge::regStats() {
  SimObject::regStats();

  // Register scalar stats
  m_total_requests_stat.name(name() + ".total_requests")
      .desc("Total requests processed by routing bridge");
  m_pc_routing_requests_stat.name(name() + ".pc_routed_requests")
      .desc("Requests routed based on PC by bridge");
  m_fallback_requests_stat.name(name() + ".fallback_requests")
      .desc("Requests routed to sequencer 0 (no PC / disabled)");

  // Per-sequencer routing counts
  m_sequencer_access_counts_stat.init(m_num_sequencers)
      .name(name() + ".sequencer_requests")
      .desc("Requests routed to each target sequencer")
      .flags(statistics::nozero);

  // PC distribution histogram
  m_pc_distribution_stat
      .init(64) // 64 bins for PC hash distribution
      .name(name() + ".pc_hash_distribution")
      .desc("Distribution of PC hash values used for routing");

  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge statistics registered (%d sequencers)",
          m_num_sequencers);
}

bool PCRoutingBridge::handleRequest(PacketPtr pkt) {
  // Increment total request counter
  if (m_enable_routing_stats) {
    m_total_requests++;
    ++m_total_requests_stat;
  }

  // Extract PC information if available
  bool has_pc = false;
  Addr pc = 0;
  int selected_sequencer = 0;

  if (pkt->req->hasPC()) {
    has_pc = true;
    pc = pkt->req->getPC();

    // For atomic operations, use address-based routing instead of PC-based
    if (pkt->cmd == MemCmd::LoadLockedReq || pkt->cmd == MemCmd::StoreCondReq) {
      // Route atomic operations by address to ensure
      // LoadLocked/StoreConditional pairs go to the same sequencer/cache for
      // atomicity
      selected_sequencer = selectSequencerByAddress(pkt->getAddr());
    } else if (m_enable_pc_routing && m_num_sequencers > 1) {
      selected_sequencer = selectSequencer(pc);
    }

    if (m_enable_routing_stats) {
      m_pc_routing_requests++;
      ++m_pc_routing_requests_stat;

      // Update PC distribution histogram
      uint64_t pc_hash = (pc >> m_pc_hash_shift) & m_pc_mask;
      m_pc_distribution_stat.sample(pc_hash % 64);
    }
  } else {
    // No PC available; default to sequencer 0
    selected_sequencer = 0;

    if (m_enable_routing_stats) {
      m_fallback_requests++;
      ++m_fallback_requests_stat;
    }
  }

  // Update per-sequencer statistics
  if (m_enable_routing_stats) {
    m_sequencer_access_counts[selected_sequencer]++;
    if (selected_sequencer < m_sequencer_access_counts_stat.size())
      m_sequencer_access_counts_stat[selected_sequencer]++;
  }

  // Debug output
  if (m_debug_pc_routing) {
    debugPrintRequest(pkt, selected_sequencer);
  }

  if (m_debug_pc_routing) {
    DPRINTF(RubyPCRoutingBridge,
            "Bridge routing request to sequencer %d (PC: 0x%llx, has_PC: %s)",
            selected_sequencer, pc, has_pc ? "yes" : "no");
  }

  // Forward request to selected sequencer
  SequencerSidePort *target_port = sequencerPorts[selected_sequencer];
  if (target_port == nullptr) {
    DPRINTF(RubyPCRoutingBridge,
            "PCRoutingBridge: Target sequencer port %d is null",
            selected_sequencer);
    return false;
  }

  // Forward request through port - full timing with flow control
  bool success = target_port->sendTimingReq(pkt);

  if (success) {
    // Track outstanding request
    outstandingRequests++;
  } else {
    // Request was blocked - queue it for retry
    blockedRequests.push(pkt);
    DPRINTF(
        RubyPCRoutingBridge,
        "PCRoutingBridge: Request to sequencer %d blocked, queued for retry",
        selected_sequencer);
  }

  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge: Forwarded timing request to sequencer %d, success: "
          "%s, outstanding: %d",
          selected_sequencer, success ? "yes" : "no", outstandingRequests);

  return success;
}

int PCRoutingBridge::selectSequencer(Addr pc) const {
  // Handle edge case: if no routing bits or only one sequencer, always use 0
  if (m_pc_routing_bits == 0 || m_num_sequencers == 1) {
    return 0;
  }

  // Use PC bits for sequencer selection
  uint64_t pc_hash = (pc >> m_pc_hash_shift) & m_pc_mask;
  int target_sequencer = pc_hash % m_num_sequencers;

  DPRINTF(RubyPCRoutingBridge, "PC 0x%llx -> hash 0x%llx -> sequencer %d", pc,
          pc_hash, target_sequencer);

  // Ensure target sequencer is valid
  assert(target_sequencer >= 0 && target_sequencer < m_num_sequencers);

  return target_sequencer;
}

int PCRoutingBridge::selectSequencerByAddress(Addr addr) const {
  // Handle edge case: if only one sequencer, always use 0
  if (m_num_sequencers == 1) {
    return 0;
  }

  // Use address bits for sequencer selection to ensure atomicity
  // For atomic operations, we need LoadLocked/StoreConditional pairs
  // to go to the same cache, so we route by address
  uint64_t addr_hash =
      (addr >> 6) & ((1ULL << m_pc_routing_bits) - 1); // Use cache line address
  int target_sequencer = addr_hash % m_num_sequencers;

  DPRINTF(RubyPCRoutingBridge,
          "Atomic: addr 0x%llx -> hash 0x%llx -> sequencer %d", addr, addr_hash,
          target_sequencer);

  // Ensure target sequencer is valid
  assert(target_sequencer >= 0 && target_sequencer < m_num_sequencers);

  return target_sequencer;
}

bool PCRoutingBridge::extractPC(PacketPtr pkt, Addr &pc) const {
  // Extract PC from packet's request
  if (pkt && pkt->req && pkt->req->hasPC()) {
    pc = pkt->req->getPC();
    return true;
  }
  return false;
}

bool PCRoutingBridge::isValidSequencerIndex(int index) const {
  return index >= 0 && index < m_num_sequencers &&
         index < sequencerPorts.size() && sequencerPorts[index] != nullptr;
}

ruby::Sequencer *PCRoutingBridge::getTargetSequencer(int index) const {
  // Sequencers are now connected via ports, not stored directly
  return nullptr;
}

void PCRoutingBridge::debugPrintRequest(PacketPtr pkt,
                                        int selected_sequencer) const {
  Addr pc = pkt->req->hasPC() ? pkt->req->getPC() : 0;
  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge: addr=0x%llx pc=0x%llx sequencer=%d cmd=%s",
          pkt->getAddr(), pc, selected_sequencer, pkt->cmd.toString());
}

void PCRoutingBridge::printStats(std::ostream &out) const {
  out << "PCRoutingBridge Statistics:\n";
  out << "  Total requests: " << m_total_requests << "\n";
  out << "  PC-based requests: " << m_pc_routing_requests << "\n";
  out << "  Fallback requests: " << m_fallback_requests << "\n";

  out << "  Requests per sequencer:\n";
  for (const auto &pair : m_sequencer_access_counts) {
    out << "    Sequencer " << pair.first << ": " << pair.second << "\n";
  }
}

void PCRoutingBridge::printConfig(std::ostream &out) const {
  out << "PCRoutingBridge Configuration:\n";
  out << "  Target sequencers: " << m_num_sequencers << "\n";
  out << "  PC routing bits: " << m_pc_routing_bits << "\n";
  out << "  PC hash shift: " << m_pc_hash_shift << "\n";
  out << "  PC mask: 0x" << std::hex << m_pc_mask << std::dec << "\n";
  out << "  Enable PC routing: " << (m_enable_pc_routing ? "yes" : "no")
      << "\n";
  out << "  Architecture: Bridge routing to " << sequencerPorts.size()
      << " target sequencers\n";
}

// CPU-side port implementation
Tick PCRoutingBridge::CpuSidePort::recvAtomic(PacketPtr pkt) {
  // Only route data memory requests (load/store), not instruction fetches
  if (pkt->isRead() || pkt->isWrite()) {
    // This is a data memory request - route using PC-based selection
    Addr pc = 0;
    bool has_pc = bridge->extractPC(pkt, pc);
    int target_sequencer = has_pc ? bridge->selectSequencer(pc) : 0;

    DPRINTF(RubyPCRoutingBridge,
            "PCRoutingBridge: Atomic data request, routing to sequencer %d",
            target_sequencer);

    return bridge->sequencerPorts[target_sequencer]->sendAtomic(pkt);
  } else {
    // Non-data request - forward to primary sequencer
    DPRINTF(RubyPCRoutingBridge,
            "PCRoutingBridge: Atomic non-data request, forwarding to primary "
            "sequencer");

    return bridge->sequencerPorts[0]->sendAtomic(pkt);
  }
}

void PCRoutingBridge::CpuSidePort::recvFunctional(PacketPtr pkt) {
  // Only route data memory requests (load/store), not instruction fetches
  if (pkt->isRead() || pkt->isWrite()) {
    // This is a data memory request - route using PC-based selection
    Addr pc = 0;
    bool has_pc = bridge->extractPC(pkt, pc);
    int target_sequencer = has_pc ? bridge->selectSequencer(pc) : 0;

    // DPRINTF(
    //     RubyPCRoutingBridge,
    //     "PCRoutingBridge: Functional data request, routing to sequencer
    //     %d\n", target_sequencer);

    bridge->sequencerPorts[target_sequencer]->sendFunctional(pkt);
  } else {
    // Non-data request - forward to primary sequencer
    // DPRINTF(RubyPCRoutingBridge, "PCRoutingBridge: Functional non-data "
    //                              "request, forwarding to primary
    //                              sequencer\n");

    bridge->sequencerPorts[0]->sendFunctional(pkt);
  }
}

bool PCRoutingBridge::CpuSidePort::recvTimingReq(PacketPtr pkt) {
  // Check if we're blocked
  if (bridge->cpuSideBlocked) {
    return false;
  }

  // Only route data memory requests (load/store), not instruction fetches
  if (pkt->isRead() || pkt->isWrite()) {
    // Check for atomic operations that need address-based routing
    if (pkt->cmd == MemCmd::LoadLockedReq || pkt->cmd == MemCmd::StoreCondReq) {
      // Atomic operations must use address-based routing to maintain
      // consistency
      DPRINTF(RubyPCRoutingBridge,
              "PCRoutingBridge: Atomic request (%s), routing based on address",
              pkt->cmd.toString());
    } else {
      // Regular data memory request - route based on PC
      DPRINTF(
          RubyPCRoutingBridge,
          "PCRoutingBridge: Data request (load/store), routing based on PC");
    }

    bool success = bridge->handleRequest(pkt);

    // If request was blocked, mark CPU side as blocked
    if (!success) {
      bridge->cpuSideBlocked = true;
    }

    return success;
  } else {
    // This is likely an instruction fetch or other request type
    // Forward directly to primary sequencer (sequencer 0) without PC routing
    DPRINTF(
        RubyPCRoutingBridge,
        "PCRoutingBridge: Non-data request, forwarding to primary sequencer");

    bool success = bridge->sequencerPorts[0]->sendTimingReq(pkt);

    if (success) {
      bridge->outstandingRequests++;
    } else {
      bridge->cpuSideBlocked = true;
    }

    return success;
  }
}

void PCRoutingBridge::CpuSidePort::recvRespRetry() {
  // Retry response - forward to appropriate sequencer ports
  // This is a simplified implementation
  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge: Receive retry response from CPU side port");
  for (auto port : bridge->sequencerPorts) {
    port->sendRetryResp();
  }
}

AddrRangeList PCRoutingBridge::CpuSidePort::getAddrRanges() const {
  // Return full address range - we route everything
  AddrRangeList ranges;
  ranges.push_back(AddrRange(0, -1)); // Full address range
  return ranges;
}

// Sequencer-side port implementation
bool PCRoutingBridge::SequencerSidePort::recvTimingResp(PacketPtr pkt) {
  // Decrement outstanding request counter
  bridge->outstandingRequests--;

  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge: Timing response from sequencer %d, outstanding: %d "
          "for %s",
          sequencerIndex, bridge->outstandingRequests, pkt->cmd.toString());

  // Forward response back to CPU side
  return bridge->cpuPort.sendTimingResp(pkt);
}

void PCRoutingBridge::SequencerSidePort::recvReqRetry() {
  // Handle retry for blocked requests
  DPRINTF(RubyPCRoutingBridge, "PCRoutingBridge: Retry from sequencer %d",
          sequencerIndex);

  // Try to send any blocked requests
  while (!bridge->blockedRequests.empty()) {
    PacketPtr pkt = bridge->blockedRequests.front();

    // Extract PC and route to appropriate sequencer
    Addr pc = 0;
    bool has_pc = bridge->extractPC(pkt, pc);
    int target_sequencer = has_pc ? bridge->selectSequencer(pc) : 0;

    // Only retry if this is the right sequencer
    if (target_sequencer == sequencerIndex) {
      bridge->blockedRequests.pop();
      bool success = sendTimingReq(pkt);

      if (success) {
        bridge->outstandingRequests++;
        // Unblock CPU side if we successfully sent a request
        if (bridge->cpuSideBlocked) {
          bridge->cpuSideBlocked = false;
          bridge->cpuPort.sendRetryReq();
        }
      } else {
        // Still blocked, put it back
        bridge->blockedRequests.push(pkt);
        break;
      }
    } else {
      // Not for this sequencer, leave it in queue
      break;
    }
  }
}

void PCRoutingBridge::SequencerSidePort::recvRangeChange() {
  // Range change from sequencer - forward to CPU side
  DPRINTF(RubyPCRoutingBridge,
          "PCRoutingBridge: Range change from sequencer %d", sequencerIndex);
  bridge->cpuPort.sendRangeChange();
}

} // namespace gem5
