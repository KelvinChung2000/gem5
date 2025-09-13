# Copyright (c) 2024 Multi-Cache Research Implementation
# All rights reserved.
#
# PC-Routing Bridge Python Parameters
# Acts as request router between CPU core and multiple Ruby sequencers

from m5.objects.SimObject import SimObject
from m5.params import *
from m5.proxy import *


class PCRoutingBridge(SimObject):
    type = "PCRoutingBridge"
    cxx_header = "mem/ruby/system/PCRoutingBridge.hh"
    cxx_class = "gem5::PCRoutingBridge"

    # Port interfaces
    cpu_side_port = ResponsePort("Port connected to CPU core")
    sequencer_side_ports = VectorRequestPort(
        "Ports connected to target sequencers"
    )

    # PC routing configuration
    num_sequencers = Param.Int(
        4, "Number of target sequencers to route between"
    )
    pc_routing_bits = Param.Int(
        4, "Number of PC bits to use for routing (0-63)"
    )
    pc_hash_shift = Param.Int(4, "Number of lower PC bits to ignore for hash")



    # Routing behavior controls
    enable_pc_routing = Param.Bool(
        True, "Enable PC-based routing (if False, route to sequencer 0)"
    )
    enable_routing_stats = Param.Bool(
        True, "Enable detailed routing statistics collection"
    )
    debug_pc_routing = Param.Bool(
        False, "Enable debug output for PC routing decisions"
    )

    # Target sequencers are connected via sequencer_side_ports - no explicit add method needed
