# Copyright (c) 2024 Dragon Protocol Implementation
# All Rights Reserved.
#
# Dragon Protocol DMA Controller Component

from m5.objects import (
    Dragon_DMA_Controller,
    MessageBuffer,
)


class DMAController(Dragon_DMA_Controller):

    _version = 0

    @classmethod
    def versionCount(cls):
        cls._version += 1  # Use count for this particular type
        return cls._version - 1

    def __init__(self, network, cache_line_size):
        """Creating Dragon DMA controller for direct memory access
        operations in Dragon protocol systems.
        """
        super().__init__()
        self.version = self.versionCount()
        self._cache_line_size = cache_line_size

        # Set required Dragon protocol parameters
        self.number_of_TBEs = 32

        self.connectQueues(network)

    def connectQueues(self, network):
        """Connect Dragon protocol message queues for DMA controller.
        DMA operations bypass cache coherence but must interact with directory.
        """
        self.mandatoryQueue = MessageBuffer()
        self.responseFromDir = MessageBuffer(ordered=True)
        self.responseFromDir.in_port = network.out_port
        self.requestToDir = MessageBuffer()
        self.requestToDir.out_port = network.in_port
