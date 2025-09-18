# Copyright (c) 2024 Dragon Protocol Implementation
# All Rights Reserved.
#
# Dragon Protocol L1 Cache Component

import math

from m5.objects import (
    ClockDomain,
    Dragon_L1Cache_Controller,
    MessageBuffer,
    RubyCache,
    RubyPrefetcher,
)

from ......isas import ISA
from .....processors.abstract_core import AbstractCore


class L1Cache(Dragon_L1Cache_Controller):

    _version = 0

    @classmethod
    def versionCount(cls):
        cls._version += 1  # Use count for this particular type
        return cls._version - 1

    def __init__(
        self,
        l1i_size,
        l1i_assoc,
        l1d_size,
        l1d_assoc,
        network,
        core: AbstractCore,
        num_l2Caches,
        cache_line_size,
        target_isa: ISA,
        clk_domain: ClockDomain,
    ):
        """Creating Dragon L1 cache controller. Consists of both instruction
        and data cache using Dragon coherence protocol.
        """
        super().__init__()

        self.version = self.versionCount()
        self._cache_line_size = cache_line_size

        # Set required Dragon protocol parameters
        self.number_of_TBEs = 32

        self.connectQueues(network)

        # This is the cache memory object that stores the cache data and tags
        self.L1Icache = RubyCache(
            size=l1i_size,
            assoc=l1i_assoc,
            start_index_bit=self._cache_line_size,
            is_icache=True,
        )
        self.L1Dcache = RubyCache(
            size=l1d_size,
            assoc=l1d_assoc,
            start_index_bit=self._cache_line_size,
            is_icache=False,
        )
        self.l2_select_num_bits = int(math.log(num_l2Caches, 2))
        self.clk_domain = clk_domain
        self.prefetcher = RubyPrefetcher(block_size=self._cache_line_size)
        self.send_evictions = core.requires_send_evicts()
        self.transitions_per_cycle = 4
        self.enable_prefetch = False

    def connectQueues(self, network):
        """Connect Dragon protocol message queues.
        Dragon protocol uses 6 virtual networks for UPDATE support.
        """
        self.mandatoryQueue = MessageBuffer()

        # Request network (virtual network 0)
        self.requestFromL1Cache = MessageBuffer()
        self.requestFromL1Cache.out_port = network.in_port

        # Response network (virtual network 1)
        self.responseFromL1Cache = MessageBuffer()
        self.responseFromL1Cache.out_port = network.in_port

        # Unblock network (virtual network 2)
        self.unblockFromL1Cache = MessageBuffer()
        self.unblockFromL1Cache.out_port = network.in_port

        # Optional queue for additional Dragon messages
        self.optionalQueue = MessageBuffer()

        # Incoming message queues
        self.requestToL1Cache = MessageBuffer()
        self.requestToL1Cache.in_port = network.out_port
        self.responseToL1Cache = MessageBuffer()
        self.responseToL1Cache.in_port = network.out_port
