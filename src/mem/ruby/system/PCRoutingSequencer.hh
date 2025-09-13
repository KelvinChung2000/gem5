/*
 * Copyright (c) 2024 Multi-Cache Research Implementation
 * All rights reserved.
 *
 * PC-Routing Ruby Sequencer Header
 * Custom sequencer that routes requests to different L1 caches based on PC
 */

#ifndef __MEM_RUBY_SYSTEM_PCROUTINGSEQUENCER_HH__
#define __MEM_RUBY_SYSTEM_PCROUTINGSEQUENCER_HH__

#include "base/logging.hh"
#include "base/statistics.hh"
#include "mem/ruby/slicc_interface/AbstractController.hh"
#include "mem/ruby/system/Sequencer.hh"
#include "params/PCRoutingSequencer.hh"
#include <cassert>
#include <unordered_map>
#include <vector>

namespace gem5 {

namespace ruby {

class CacheMemory;

/**
 * PC-aware Ruby sequencer that routes requests to different L1 caches
 * based on Program Counter (PC) values.
 */
class PCRoutingSequencer : public Sequencer {
public:
  typedef PCRoutingSequencerParams Params;
  PCRoutingSequencer(const Params &p);
  ~PCRoutingSequencer();

  // Override the main request handling method
  RequestStatus makeRequest(PacketPtr pkt) override;

  // Initialization and configuration
  void init() override;

  // Statistics and debugging
  void regStats() override;
  void printStats(std::ostream &out) const;
  void printConfig(std::ostream &out) const;

  // Provide a public hook so Python configuration can supply the set of
  // L1 controllers whose mandatory queues we may dynamically target.
  void
  setControllerReferences(const std::vector<AbstractController *> &controllers);

private:
  // PC-based routing logic
  int selectCacheInstance(Addr pc) const;
  CacheMemory *getCacheForInstance(int instance) const;
  bool routeRequestToCache(PacketPtr pkt, int cache_instance);

  // Configuration parameters
  const int m_num_cache_instances;
  const int m_pc_routing_bits;
  const int m_pc_hash_shift;
  const bool m_enable_pc_routing;
  const bool m_enable_routing_stats;
  const bool m_debug_pc_routing;

  // Cache instance references
  std::vector<CacheMemory *> m_l1d_caches;

  // Cache controllers for accessing mandatory queues
  std::vector<AbstractController *> m_l1d_controllers;
  // Version numbers (from params) used to resolve controller pointers
  std::vector<uint32_t> m_controller_versions;

  // PC routing state
  uint64_t m_pc_mask;

  // gem5 Statistics (registered in regStats)
  statistics::Scalar m_total_requests_stat;
  statistics::Scalar m_pc_routing_requests_stat;
  statistics::Scalar m_fallback_requests_stat;
  statistics::Vector
      m_cache_access_counts_stat; // dynamic length set in regStats

  // Legacy statistics (for internal tracking)
  mutable std::unordered_map<int, uint64_t> m_cache_access_counts;
  mutable uint64_t m_total_requests;
  mutable uint64_t m_pc_routing_requests;
  mutable uint64_t m_fallback_requests;

  // Helper methods
  void initializeCacheReferences();
  RequestStatus routeToController(PacketPtr pkt, int controller_instance);
  RequestStatus
  insertIntoTargetMandatoryQueue(PacketPtr pkt,
                                 AbstractController *target_controller,
                                 int controller_instance);
  void debugPrintRequest(PacketPtr pkt, int selected_cache) const;
  void updateRoutingStats(int cache_instance, bool had_pc) const;

  // Internal helper to perform a scoped swap of the base Sequencer's
  // attached data cache pointer. We cannot directly access m_dataCache_ptr
  // (private in Sequencer) so we expose a minimal protected setter via
  // friendship (added in Sequencer) or fallback to const_cast hack if not
  // available. To keep the change localized we duplicate a tiny shim here.
  class ScopedDataCacheSwap {
    Sequencer &seq;
    CacheMemory *old_ptr;

  public:
    ScopedDataCacheSwap(Sequencer &s, CacheMemory *replacement,
                        CacheMemory *&ref_to_private);
    ~ScopedDataCacheSwap();
  };
};

} // namespace ruby
} // namespace gem5

#endif // __MEM_RUBY_SYSTEM_PCROUTINGSEQUENCER_HH__
