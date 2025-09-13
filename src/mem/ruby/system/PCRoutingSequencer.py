# Copyright (c) 2024 Multi-Cache Research Implementation
#
# PC-Routing Ruby Sequencer
# Custom sequencer that routes requests to different L1 caches based on PC

# Import the standard Ruby sequencer as our base
import sys

from m5.params import (
    Param,
    VectorParam,
)
from m5.proxy import *  # Needed for existing RubySequencer dependencies

sys.path.append("/home/kelvin/MachSuite/gem5/src/python")

try:
    from m5.objects.Sequencer import RubySequencer

    IMPORTS_SUCCESSFUL = True
except ImportError as e:
    print(f"Warning: Could not import RubySequencer: {e}")
    IMPORTS_SUCCESSFUL = False


class PCRoutingSequencer(RubySequencer):
    """
    PC-aware Ruby sequencer that routes requests to different L1 caches
    based on Program Counter (PC) values.

    This sequencer extends the standard RubySequencer to:
    1. Extract PC information from memory requests
    2. Use PC bits to select which L1D cache instance to use
    3. Route the request to the appropriate cache controller
    4. Maintain statistics on PC-based routing effectiveness
    """

    type = "PCRoutingSequencer"
    cxx_class = "gem5::ruby::PCRoutingSequencer"
    cxx_header = "mem/ruby/system/PCRoutingSequencer.hh"

    # PC routing configuration parameters
    num_cache_instances = Param.Int(
        4, "Number of L1D cache instances to route between"
    )
    pc_routing_bits = Param.Int(
        4, "Number of PC bits to use for cache selection"
    )
    pc_hash_shift = Param.Int(2, "Number of PC bits to ignore (for alignment)")
    enable_pc_routing = Param.Bool(
        True, "Enable PC-based routing (vs. round-robin)"
    )

    # References to the multiple L1D cache controllers (as RubyCache objects)
    l1d_caches = VectorParam.RubyCache(
        "Vector of L1D cache instances for routing"
    )
    # Instead of passing controller objects (which caused recursive parenting),
    # pass just their version numbers so C++ can resolve pointers after init.
    controller_versions = VectorParam.Int(
        [], "Version numbers of L1D cache controllers for routing resolution"
    )

    # Note: We'll get controller references from l1d_caches at runtime

    # Statistics and debugging
    enable_routing_stats = Param.Bool(
        True, "Enable detailed routing statistics"
    )
    debug_pc_routing = Param.Bool(False, "Enable PC routing debug output")

    def __init__(self, **kwargs):
        super().__init__(**kwargs)

    def connectMultiCaches(self, l1d_cache_list):
        """
        Helper method to connect this sequencer to multiple L1D caches.

        Args:
            l1d_cache_list: List of L1Cache objects to route between
        """
        if not l1d_cache_list:
            raise ValueError("l1d_cache_list cannot be empty")

        # Set the vector of L1D caches
        self.l1d_caches = l1d_cache_list

        # Update number of cache instances to match actual count
        self.num_cache_instances = len(l1d_cache_list)

        # Connect to the primary cache (used for I-cache and fallback)
        self.dcache = l1d_cache_list[0]

        print(
            f"PCRoutingSequencer connected to {len(l1d_cache_list)} L1D cache instances"
        )
        print(f"  - PC routing bits: {self.pc_routing_bits}")
        print(f"  - PC hash shift: {self.pc_hash_shift}")
        print(f"  - Enable PC routing: {self.enable_pc_routing}")

    # Removed setControllerReferences to avoid SimObject re-parent recursion. Use
    # controller_versions param instead.


if __name__ == "__main__":
    print("PC-Routing Sequencer Python interface loaded successfully!")
    print("Key features:")
    print("  - PC-based cache routing")
    print("  - Multiple L1D cache instance support")
    print("  - Configurable routing parameters")
    print("  - Statistics collection")
