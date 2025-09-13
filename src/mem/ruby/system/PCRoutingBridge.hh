/*
 * Copyright (c) 2024 Multi-Cache Research Implementation
 * All rights reserved.
 *
 * PC-Routing Bridge Header
 * Acts as request router between CPU core and multiple Ruby sequencers
 */

#ifndef __MEM_RUBY_SYSTEM_PC_ROUTING_BRIDGE_HH__
#define __MEM_RUBY_SYSTEM_PC_ROUTING_BRIDGE_HH__

#include "base/logging.hh"
#include "base/statistics.hh"
#include "mem/port.hh"
#include "params/PCRoutingBridge.hh"
#include "sim/sim_object.hh"
#include <cassert>
#include <queue>
#include <unordered_map>
#include <vector>

namespace gem5 {

namespace ruby {
class Sequencer;
}

/**
 * PC-aware routing bridge that distributes requests to multiple Ruby
 * sequencers.
 *
 * Architecture:
 * CPU Core → PCRoutingBridge → Multiple Sequencers → Individual Controllers +
 * Caches
 *
 * This bridge receives requests from CPU core, extracts PC information,
 * selects target sequencer based on PC hash, and forwards request to
 * appropriate sequencer. Each sequencer maintains its own complete cache
 * statistics.
 */
class PCRoutingBridge : public SimObject {
public:
  typedef PCRoutingBridgeParams Params;
  PCRoutingBridge(const Params &p);
  ~PCRoutingBridge();

  // SimObject interface
  void init() override;
  void regStats() override;

  // Port access methods for Python binding
  Port &getPort(const std::string &if_name,
                PortID idx = InvalidPortID) override;

  // Bridge configuration methods
  void printStats(std::ostream &out) const;
  void printConfig(std::ostream &out) const;

private:
  /**
   * CPU-side port that receives requests from CPU cores
   */
  class CpuSidePort : public ResponsePort {
  private:
    PCRoutingBridge *bridge;

  public:
    CpuSidePort(const std::string &_name, PCRoutingBridge *_bridge)
        : ResponsePort(_name), bridge(_bridge) {}

  protected:
    Tick recvAtomic(PacketPtr pkt) override;
    void recvFunctional(PacketPtr pkt) override;
    bool recvTimingReq(PacketPtr pkt) override;
    void recvRespRetry() override;
    AddrRangeList getAddrRanges() const override;
  };

  /**
   * Sequencer-side port that forwards requests to target sequencers
   */
  class SequencerSidePort : public RequestPort {
  private:
    PCRoutingBridge *bridge;
    int sequencerIndex;

  public:
    SequencerSidePort(const std::string &_name, PCRoutingBridge *_bridge,
                      int _sequencerIndex)
        : RequestPort(_name), bridge(_bridge), sequencerIndex(_sequencerIndex) {
    }

  protected:
    bool recvTimingResp(PacketPtr pkt) override;
    void recvReqRetry() override;
    void recvRangeChange() override;
  };

  // Port instances
  CpuSidePort cpuPort;
  std::vector<SequencerSidePort *> sequencerPorts;

  // PC-based routing logic
  int selectSequencer(Addr pc) const;
  int selectSequencerByAddress(Addr addr) const;

  // Configuration parameters
  const int m_num_sequencers;
  const int m_pc_routing_bits;
  const int m_pc_hash_shift;
  const bool m_enable_pc_routing;
  const bool m_enable_routing_stats;
  const bool m_debug_pc_routing;

  // Target sequencers are connected via sequencerPorts

  // PC routing state
  uint64_t m_pc_mask;

  // Statistics
  statistics::Scalar m_total_requests_stat;
  statistics::Scalar m_pc_routing_requests_stat;
  statistics::Scalar m_fallback_requests_stat;
  statistics::Vector m_sequencer_access_counts_stat;
  statistics::Histogram m_pc_distribution_stat;

  // Internal tracking
  mutable std::unordered_map<int, uint64_t> m_sequencer_access_counts;
  mutable uint64_t m_total_requests;
  mutable uint64_t m_pc_routing_requests;
  mutable uint64_t m_fallback_requests;

  // Flow control for timing requests
  int outstandingRequests;
  bool cpuSideBlocked;
  std::queue<PacketPtr> blockedRequests;

  // Request/response handling
  bool handleRequest(PacketPtr pkt);
  void handleResponse(PacketPtr pkt);

  // Helper methods
  void debugPrintRequest(PacketPtr pkt, int selected_sequencer) const;
  void updateRoutingStats(int sequencer_index, bool had_pc) const;
  bool isValidSequencerIndex(int index) const;
  ruby::Sequencer *getTargetSequencer(int index) const;
  bool extractPC(PacketPtr pkt, Addr &pc) const;
};

} // namespace gem5

#endif // __MEM_RUBY_SYSTEM_PC_ROUTING_BRIDGE_HH__
