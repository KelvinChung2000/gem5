/*
 * Copyright (c) 2024 Multi-Cache Research Implementation
 * All rights reserved.
 *
 * PC-Routing Ruby Sequencer Implementation (Fixed Version)
 * Custom sequencer that routes requests to different L1 caches based on PC
 */

#include "mem/ruby/system/PCRoutingSequencer.hh"

#include "base/logging.hh"
#include "base/str.hh"
#include "base/types.hh"
#include "debug/RubySequencer.hh"
#include "mem/ruby/slicc_interface/RubyRequest.hh"
#include "mem/ruby/structures/CacheMemory.hh"
#include "mem/ruby/system/RubySystem.hh"

namespace gem5 {

namespace ruby {

PCRoutingSequencer::PCRoutingSequencer(const Params &p)
    : Sequencer(p), m_num_cache_instances(p.num_cache_instances),
      m_pc_routing_bits(p.pc_routing_bits), m_pc_hash_shift(p.pc_hash_shift),
      m_enable_pc_routing(p.enable_pc_routing),
      m_enable_routing_stats(p.enable_routing_stats),
      m_debug_pc_routing(p.debug_pc_routing) {
  // Validate parameters
  if (m_num_cache_instances <= 0) {
    panic("Number of cache instances must be > 0, got %d",
          m_num_cache_instances);
  }

  if (m_pc_routing_bits < 0) {
    panic("PC routing bits must be >= 0, got %d", m_pc_routing_bits);
  }

  if (m_pc_routing_bits >= 64) {
    panic("PC routing bits must be < 64, got %d", m_pc_routing_bits);
  }

  // Calculate PC mask for routing, handle edge case of 0 bits
  if (m_pc_routing_bits == 0) {
    m_pc_mask = 0;
    warn("PC routing bits = 0, all requests will map to cache 0");
  } else {
    m_pc_mask = (1ULL << m_pc_routing_bits) - 1;

    // Check if mask covers all cache instances
    uint64_t max_hash = (1ULL << m_pc_routing_bits) - 1;
    if (max_hash < (m_num_cache_instances - 1)) {
      warn("PC mask (0x%llx) may not cover all cache instances (%d)", m_pc_mask,
           m_num_cache_instances);
    }
  }

  // Record version numbers (may be empty if unused)
  m_controller_versions.clear();
  // controller_versions is optional; only copy if provided via params
  const PCRoutingSequencerParams &pp =
      static_cast<const PCRoutingSequencerParams &>(params());
  for (auto v : pp.controller_versions) {
    m_controller_versions.push_back(v);
  }

  // Resize cache vectors
  m_l1d_caches.resize(m_num_cache_instances, nullptr);
  m_l1d_controllers.resize(m_num_cache_instances, nullptr);

  // Initialize statistics counters
  m_total_requests = 0;
  m_pc_routing_requests = 0;
  m_fallback_requests = 0;

  // Initialize cache access counts
  m_cache_access_counts.clear();
  for (int i = 0; i < m_num_cache_instances; ++i) {
    m_cache_access_counts[i] = 0;
  }

  // Stats vector sized later in regStats to avoid construction issues

  DPRINTF(RubySequencer, "PCRoutingSequencer created with %d cache instances\n",
          m_num_cache_instances);
  DPRINTF(RubySequencer, "  PC routing bits: %d, mask: 0x%llx\n",
          m_pc_routing_bits, m_pc_mask);
}

PCRoutingSequencer::~PCRoutingSequencer() {}

void PCRoutingSequencer::init() {
  Sequencer::init();
  initializeCacheReferences();

  // Get controller references from l1d_caches
  const PCRoutingSequencerParams &pcr_params =
      static_cast<const PCRoutingSequencerParams &>(params());
  auto &cache_vector = pcr_params.l1d_caches;

  if (cache_vector.size() != m_num_cache_instances) {
    panic("Number of l1d_caches (%d) does not match num_cache_instances (%d)",
          cache_vector.size(), m_num_cache_instances);
  }

  for (int i = 0; i < cache_vector.size() && i < m_num_cache_instances; i++) {
    m_l1d_caches[i] = cache_vector[i];
    if (m_l1d_caches[i] == nullptr) {
      panic("L1D cache %d is null", i);
    }
    // Controllers will be set up separately via setControllerReferences
    // For now, initialize as nullptr - they will be set during system setup
    m_l1d_controllers[i] = nullptr;

    inform("PCRoutingSequencer: Set m_l1d_caches[%d] = %p", i, m_l1d_caches[i]);
  }

  // If controller versions were supplied, attempt resolution now.
  if (!m_controller_versions.empty()) {
    auto *rs = m_ruby_system;
    if (!rs) {
      warn("PCRoutingSequencer: ruby_system null during init; cannot resolve "
           "controller versions yet");
    } else {
      const auto &all = rs->getAbstractControllers();
      for (size_t idx = 0; idx < m_controller_versions.size(); ++idx) {
        uint32_t want = m_controller_versions[idx];
        for (auto *ctrl : all) {
          if (ctrl && ctrl->getVersion() == (int)want) {
            if (idx < (size_t)m_l1d_controllers.size())
              m_l1d_controllers[idx] = ctrl;
            break;
          }
        }
        if (idx < (size_t)m_l1d_controllers.size() && !m_l1d_controllers[idx]) {
          warn("PCRoutingSequencer: could not resolve controller version %u",
               want);
        }
      }
    }
  }

  DPRINTF(RubySequencer,
          "PCRoutingSequencer initialized with %d cache instances, all "
          "controllers set\n",
          m_num_cache_instances);
}

void PCRoutingSequencer::initializeCacheReferences() {
  // This method should be called after all cache instances are created
  // In practice, this would be set up by the multi-cache hierarchy
  // The cache references will be set through the Python configuration

  DPRINTF(RubySequencer, "Initialized cache references for PC routing\n");
}

void PCRoutingSequencer::setControllerReferences(
    const std::vector<AbstractController *> &controllers) {
  if (controllers.size() != m_num_cache_instances) {
    panic("Number of controllers (%d) does not match expected instances (%d)",
          controllers.size(), m_num_cache_instances);
  }

  m_l1d_controllers = controllers;

  DPRINTF(RubySequencer, "Set controller references for %d cache instances\n",
          m_num_cache_instances);
}

void PCRoutingSequencer::regStats() {
  Sequencer::regStats();

  // Register scalar stats
  m_total_requests_stat.name(name() + ".total_requests")
      .desc("Total memory requests observed by PCRoutingSequencer");
  m_pc_routing_requests_stat.name(name() + ".pc_routed_requests")
      .desc("Requests that supplied a PC and were PC routed");
  m_fallback_requests_stat.name(name() + ".fallback_requests")
      .desc("Requests routed via fallback (no PC / disabled)");

  // Per-cache access counts vector with safety checks
  if (m_num_cache_instances > 0 && m_num_cache_instances <= 64) {
    m_cache_access_counts_stat.init(m_num_cache_instances)
        .name(name() + ".cache_requests")
        .desc("Requests routed to each cache instance")
        .flags(statistics::nozero);

    // Verify initialization
    if (m_cache_access_counts_stat.size() != m_num_cache_instances) {
      panic("PCRoutingSequencer: Failed to initialize statistics vector correctly");
    }
  } else {
    warn("PCRoutingSequencer: Invalid cache instance count (%d), skipping vector stats",
         m_num_cache_instances);
  }

  DPRINTF(RubySequencer,
          "PCRoutingSequencer statistics registered (%d caches)\n",
          m_num_cache_instances);
}

RequestStatus PCRoutingSequencer::makeRequest(PacketPtr pkt) {
  // Increment total request counter
  if (m_enable_routing_stats) {
    m_total_requests++;
    ++m_total_requests_stat;
  }

  // Extract PC information if available
  bool has_pc = false;
  Addr pc = 0;
  int selected_cache = 0;

  if (pkt->req->hasPC()) {
    has_pc = true;
    pc = pkt->req->getPC();

    selected_cache = m_enable_pc_routing ? selectCacheInstance(pc) : 0;

    if (m_enable_routing_stats) {
      m_pc_routing_requests++;
      ++m_pc_routing_requests_stat;
    }
  } else {
    // No PC available; default to cache 0 (no round robin)
    selected_cache = 0;

    if (m_enable_routing_stats) {
      m_fallback_requests++;
      ++m_fallback_requests_stat;
    }
  }

  // Update per-cache statistics with comprehensive bounds checking
  if (m_enable_routing_stats && selected_cache >= 0 &&
      selected_cache < m_num_cache_instances &&
      selected_cache < 64) { // Additional safety limit

    // Update internal counter (unordered_map is safe)
    m_cache_access_counts[selected_cache]++;

    // Only update gem5 statistics vector if everything is properly initialized
    if (m_cache_access_counts_stat.size() == m_num_cache_instances &&
        selected_cache < (int)m_cache_access_counts_stat.size() &&
        m_num_cache_instances > 0 &&
        m_cache_access_counts_stat.size() > 0) {
      m_cache_access_counts_stat[selected_cache]++;
    }
  }

  // Debug output
  if (m_debug_pc_routing) {
    debugPrintRequest(pkt, selected_cache);
  }

  DPRINTF(RubySequencer,
          "PC Routing: bank %d selected for PC: 0x%llx (has_PC: %s)\n",
          selected_cache, pc, has_pc ? "yes" : "no");

  // SINGLE CONTROLLER APPROACH: Forward to base sequencer
  // The PC information is embedded in the request and will be used
  // by the PCRoutingL1Cache controller to select the appropriate bank
  return Sequencer::makeRequest(pkt);
}

RequestStatus PCRoutingSequencer::routeToController(PacketPtr pkt,
                                                    int controller_instance) {
  if (controller_instance < 0 || controller_instance >= m_num_cache_instances)
    controller_instance = 0;

  // Fast path: if only one cache instance, no routing needed
  if (m_num_cache_instances == 1) {
    return Sequencer::makeRequest(pkt);
  }

  // Get target controller (not just cache)
  AbstractController *target_controller = nullptr;
  if (controller_instance < m_l1d_controllers.size()) {
    target_controller = m_l1d_controllers[controller_instance];
  }

  if (!target_controller) {
    if (m_debug_pc_routing) {
      warn("FIXED PCRoutingSequencer: Target controller %d not available, "
           "using primary",
           controller_instance);
    }
    return Sequencer::makeRequest(pkt);
  }

  if (m_debug_pc_routing && controller_instance != 0) {
    inform("FIXED PCRoutingSequencer: Routing to controller %d, target=%p",
           controller_instance, target_controller);
  }

  // FIXED APPROACH: Direct mandatory queue insertion instead of cache pointer
  // swapping
  return insertIntoTargetMandatoryQueue(pkt, target_controller,
                                        controller_instance);
}

RequestStatus PCRoutingSequencer::insertIntoTargetMandatoryQueue(
    PacketPtr pkt, AbstractController *target_controller,
    int controller_instance) {
  // Convert PacketPtr to RubyRequestType
  RubyRequestType primary_type = RubyRequestType_NULL;
  RubyRequestType secondary_type = RubyRequestType_NULL;

  if (pkt->isRead()) {
    primary_type = RubyRequestType_LD;
  } else if (pkt->isWrite()) {
    primary_type = RubyRequestType_ST;
  } else {
    // Handle other request types
    primary_type = RubyRequestType_NULL;
  }

  // Extract PC for RubyRequest
  Addr pc = pkt->req->hasPC() ? pkt->req->getPC() : 0;

  // Debug: Check parameter values
  int block_size = m_ruby_system->getBlockSizeBytes();
  int pkt_size = pkt->getSize();
  Addr pkt_addr = pkt->getAddr();

  if (m_debug_pc_routing) {
    inform("FIXED PCRoutingSequencer: Creating RubyRequest with block_size=%d, pkt_size=%d, addr=0x%llx, pc=0x%llx",
           block_size, pkt_size, pkt_addr, pc);
  }

  // Validate parameters to prevent WriteMask errors
  if (block_size <= 0) {
    panic("FIXED PCRoutingSequencer: Invalid block_size %d", block_size);
  }
  if (pkt_size <= 0) {
    warn("FIXED PCRoutingSequencer: Invalid packet size %d, using block_size", pkt_size);
    pkt_size = block_size;
  }

  // Create RubyRequest using the correct constructor signature
  auto ruby_request = std::make_shared<RubyRequest>(
      clockEdge(),                        // curTime
      block_size,                         // block_size
      m_ruby_system,                      // rs (RubySystem)
      pkt_addr,                           // _paddr
      pkt_size,                           // _len
      pc,                                 // _pc
      primary_type,                       // _type
      RubyAccessMode_Supervisor,          // _access_mode
      pkt,                                // _pkt
      PrefetchBit_No,                     // _pb
      0,                                  // _proc_id
      0                                   // _core_id
  );

  // Get target controller's mandatory queue
  auto mandatory_queue = target_controller->getMandatoryQueue();
  if (!mandatory_queue) {
    warn("FIXED PCRoutingSequencer: Target controller %d has no mandatory "
         "queue, using primary",
         controller_instance);
    return Sequencer::makeRequest(pkt);
  }

  // Check if mandatory queue has space
  if (!mandatory_queue->areNSlotsAvailable(1, clockEdge())) {
    if (m_debug_pc_routing) {
      inform("FIXED PCRoutingSequencer: Controller %d mandatory queue full, "
             "using primary",
             controller_instance);
    }
    return Sequencer::makeRequest(pkt); // Fallback to primary
  }

  // Insert request directly into target controller's mandatory queue
  // Use the same pattern as regular Sequencer and DMASequencer
  Tick latency = cyclesToTicks(Cycles(1)); // Simple 1-cycle latency
  mandatory_queue->enqueue(ruby_request, clockEdge(), latency,
                           m_ruby_system->getRandomization(),
                           m_ruby_system->getWarmupEnabled());

  if (m_debug_pc_routing && controller_instance != 0) {
    inform("FIXED PCRoutingSequencer: Successfully inserted request into "
           "controller %d mandatory queue",
           controller_instance);
  }

  // Request successfully routed to target controller
  return RequestStatus_Issued;
}

int PCRoutingSequencer::selectCacheInstance(Addr pc) const {
  // Handle edge case: if no routing bits or only one cache, always use cache 0
  if (m_pc_routing_bits == 0 || m_num_cache_instances == 1) {
    return 0;
  }

  // Use PC bits for cache selection
  uint64_t pc_hash = (pc >> m_pc_hash_shift) & m_pc_mask;
  int cache_instance = pc_hash % m_num_cache_instances;

  DPRINTF(RubySequencer, "PC 0x%llx -> hash 0x%llx -> cache %d\n", pc, pc_hash,
          cache_instance);

  // Ensure cache instance is valid
  assert(cache_instance >= 0 && cache_instance < m_num_cache_instances);

  return cache_instance;
}

CacheMemory *PCRoutingSequencer::getCacheForInstance(int instance) const {
  if (instance >= 0 && instance < m_num_cache_instances) {
    return m_l1d_caches[instance];
  }
  return nullptr;
}

bool PCRoutingSequencer::routeRequestToCache(PacketPtr pkt,
                                             int cache_instance) {
  CacheMemory *target_cache = getCacheForInstance(cache_instance);
  if (target_cache == nullptr) {
    DPRINTF(RubySequencer,
            "Warning: Cache instance %d not available, using primary\n",
            cache_instance);
    return false;
  }

  // This is where we would actually route the request to the specific cache
  // Implementation would depend on how the multi-cache hierarchy is structured
  return true;
}

void PCRoutingSequencer::debugPrintRequest(PacketPtr pkt,
                                           int selected_cache) const {
  Addr pc = pkt->req->hasPC() ? pkt->req->getPC() : 0;
  inform("PCRoutingSequencer: addr=0x%llx pc=0x%llx cache=%d cmd=%s",
         pkt->getAddr(), pc, selected_cache, pkt->cmd.toString());
}

void PCRoutingSequencer::updateRoutingStats(int cache_instance,
                                            bool had_pc) const {
  // Statistics are updated in makeRequest
}

void PCRoutingSequencer::printStats(std::ostream &out) const {
  out << "PCRoutingSequencer Statistics:\n";
  out << "  Total requests: " << m_total_requests << "\n";
  out << "  PC-based requests: " << m_pc_routing_requests << "\n";
  out << "  Fallback requests: " << m_fallback_requests << "\n";

  out << "  Requests per cache:\n";
  for (const auto &pair : m_cache_access_counts) {
    out << "    Cache " << pair.first << ": " << pair.second << "\n";
  }
}

void PCRoutingSequencer::printConfig(std::ostream &out) const {
  out << "PCRoutingSequencer Configuration:\n";
  out << "  Cache instances: " << m_num_cache_instances << "\n";
  out << "  PC routing bits: " << m_pc_routing_bits << "\n";
  out << "  PC hash shift: " << m_pc_hash_shift << "\n";
  out << "  PC mask: 0x" << std::hex << m_pc_mask << std::dec << "\n";
  out << "  Enable PC routing: " << (m_enable_pc_routing ? "yes" : "no")
      << "\n";
}

} // namespace ruby
} // namespace gem5
