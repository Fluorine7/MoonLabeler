// SPDX-License-Identifier: GPL-3.0-or-later
#include "TerrainComputeBackend.h"
#include "TerrainComputeShader.h"

#import <Metal/Metal.h>
#include <cstring>
#include <stdexcept>

namespace moon::terrain {
namespace {

[[noreturn]] void metalError(NSError *error) {
    const char *message = error.localizedDescription.UTF8String;
    throw std::runtime_error(message ? message : "Metal terrain compute failed");
}

struct MetalStrip : Dispatch {
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> pipeline;
    id<MTLBuffer> grid, coords, result;

    void run(const float *positions, const float *params, std::uint32_t *values, int count) override {
        @autoreleasepool {
            std::memcpy(coords.contents, positions, count*6*sizeof(float));
            id<MTLCommandBuffer> command = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
            if (!encoder) metalError(command.error);
            [encoder setComputePipelineState:pipeline];
            [encoder setBuffer:grid offset:0 atIndex:0];
            [encoder setBuffer:coords offset:0 atIndex:1];
            [encoder setBytes:params length:27*sizeof(float) atIndex:2];
            [encoder setBuffer:result offset:0 atIndex:3];
            [encoder dispatchThreadgroups:MTLSizeMake((count+255)/256, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
            [encoder endEncoding];
            [command commit];
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted) metalError(command.error);
            std::memcpy(values, result.contents, count*sizeof(std::uint32_t));
        }
    }
};

struct MetalBackend : Backend {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> pipeline;

    MetalBackend() {
        device = MTLCreateSystemDefaultDevice();
        if (!device) throw std::runtime_error("No Metal device");
        queue = [device newCommandQueue];
        MTLCompileOptions *options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *)) options.mathMode = MTLMathModeSafe;
        else options.fastMathEnabled = NO;
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:shader]
                                                      options:options error:&error];
        if (!library) metalError(error);
        id<MTLFunction> function = [library newFunctionWithName:@"moon_terrain"];
        if (!function) metalError(nil);
        pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        if (!queue || !pipeline || pipeline.maxTotalThreadsPerThreadgroup < 256) metalError(error);
        name = std::string(device.name.UTF8String) + " · Metal";
    }

    std::unique_ptr<Dispatch> prepare(const float *dem, int cells, int capacity) override {
        @autoreleasepool {
            auto work = std::make_unique<MetalStrip>();
            work->queue = queue;
            work->pipeline = pipeline;
            const auto mode = MTLResourceStorageModeShared;
            work->grid = [device newBufferWithBytes:dem length:cells*sizeof(float) options:mode];
            work->coords = [device newBufferWithLength:capacity*6*sizeof(float) options:mode];
            work->result = [device newBufferWithLength:capacity*sizeof(std::uint32_t) options:mode];
            if (!work->grid || !work->coords || !work->result) metalError(nil);
            return work;
        }
    }
};
} // namespace

std::unique_ptr<Backend> openDevice() {
    @autoreleasepool {
        return std::make_unique<MetalBackend>();
    }
}
} // namespace moon::terrain
