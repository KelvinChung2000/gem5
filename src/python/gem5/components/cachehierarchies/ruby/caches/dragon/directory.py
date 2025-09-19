# Copyright (c) 2024 Dragon Protocol Implementation
# All Rights Reserved.
#
# Dragon Protocol Directory Controller Component

from m5.objects import (
    Dragon_Directory_Controller,
    MessageBuffer,
    RubyDirectoryMemory,
)


class Directory(Dragon_Directory_Controller):

    _version = 0

    @classmethod
    def versionCount(cls):
        cls._version += 1  # Use count for this particular type
        return cls._version - 1

    def __init__(self, network, cache_line_size, mem_range, port):
        """Creating Dragon directory controller for handling memory requests
        and coordinating UPDATE messages in Dragon protocol.
        """
        super().__init__()
        self.version = self.versionCount()
        self._cache_line_size = cache_line_size

        # Set required Dragon protocol parameters
        self.number_of_TBEs = 32

        self.connectQueues(network)

        self.addr_ranges = [mem_range]
        self.directory = RubyDirectoryMemory(block_size=cache_line_size)
        # Connect this directory to the memory side.
        self.memory_out_port = port

    def connectQueues(self, network):
        """Connect Dragon protocol message queues for directory controller.
        Dragon protocol requires additional support for UPDATE coordination.
        """
        # Incoming request queues
        self.requestToDir = MessageBuffer()
        self.requestToDir.in_port = network.out_port
        self.responseToDir = MessageBuffer()
        self.responseToDir.in_port = network.out_port
        self.dmaRequestToDir = MessageBuffer(ordered=True)
        self.dmaRequestToDir.in_port = network.out_port
        self.unblockToDir = MessageBuffer()
        self.unblockToDir.in_port = network.out_port

        # Outgoing response queues
        self.responseFromDir = MessageBuffer()
        self.responseFromDir.out_port = network.in_port
        self.dmaResponseFromDir = MessageBuffer()
        self.dmaResponseFromDir.out_port = network.in_port
        self.forwardFromDir = MessageBuffer()
        self.forwardFromDir.out_port = network.in_port

        # Memory interface queues
        self.requestToMemory = MessageBuffer()
        self.responseFromMemory = MessageBuffer()
