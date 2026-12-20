#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    K = 2048,
    Rows = 248320,
    Lanes = 32,
    GroupSize = 128,
    MailboxBytes = 2 << 20,
    InputOffset = 16384,
    OutputOffset = 32768,
    ScratchBytes = 16384,
    ReadyMagic = 0x34475055
};

static const off_t weightOffset = 11006560LL + 22763343360LL;
static const size_t weightBytes = (size_t)Rows * (K / 32) * 34;

static size_t rounded(size_t bytes, size_t page) {
    return (bytes + page - 1) & ~(page - 1);
}

static void *mapFile(const char *path, off_t offset, size_t bytes, int protection) {
    int fd = open(path, protection & PROT_WRITE ? O_RDWR : O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    if (st.st_size < offset + (off_t)bytes) {
        fprintf(stderr, "%s: file too short for mapping\n", path);
        exit(EXIT_FAILURE);
    }
    void *base = mmap(NULL, bytes, protection, MAP_SHARED, fd, offset);
    if (base == MAP_FAILED) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    close(fd);
    return base;
}

static int failure(const char *what, NSError *error) {
    fprintf(stderr, "%s%s%s\n", what, error ? ": " : "", error ? error.localizedDescription.UTF8String : "");
    return EXIT_FAILURE;
}

static id<MTLComputePipelineState> pipeline(id<MTLDevice> device, id<MTLLibrary> library,
                                             NSString *name, NSUInteger threads) {
    id<MTLFunction> function = [library newFunctionWithName:name];
    if (!function) {
        fprintf(stderr, "Missing Metal function: %s\n", name.UTF8String);
        exit(EXIT_FAILURE);
    }
    NSError *error = nil;
    id<MTLComputePipelineState> state = [device newComputePipelineStateWithFunction:function error:&error];
    if (!state) exit(failure(name.UTF8String, error));
    if (state.threadExecutionWidth != Lanes || state.maxTotalThreadsPerThreadgroup < threads) {
        fprintf(stderr, "%s: unsupported SIMD width or threadgroup size\n", name.UTF8String);
        exit(EXIT_FAILURE);
    }
    return state;
}

int main(int argc, const char *argv[]) {
    pid_t parent = getppid();
    if (argc != 4) return failure("Usage: bridge weights.raw mailbox head.metal", nil);
    if (parent == 1) return failure("Launcher exited", nil);
    signal(SIGPIPE, SIG_IGN);
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return failure("No Metal device", nil);
        NSError *error = nil;
        NSString *source = [NSString stringWithContentsOfFile:@(argv[3]) encoding:NSUTF8StringEncoding error:&error];
        if (!source) return failure(argv[3], error);
        MTLCompileOptions *options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *)) {
            options.mathMode = MTLMathModeSafe;
            options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
        } else {
            return failure("Metal head requires macOS 15 or later", nil);
        }
        id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
        if (!library) return failure(argv[3], error);
        id<MTLComputePipelineState> project = pipeline(device, library, @"project", GroupSize);
        id<MTLComputePipelineState> prepare = nil;
        id<MTLBuffer> scratch = nil;
        if ([library.functionNames containsObject:@"prepare_input"]) {
            prepare = pipeline(device, library, @"prepare_input", Lanes);
            scratch = [device newBufferWithLength:ScratchBytes options:MTLResourceStorageModePrivate];
            if (!scratch) return failure("Cannot allocate Metal scratch buffer", nil);
        }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        if (!queue) return failure("Cannot create Metal command queue", nil);

        size_t page = getpagesize();
        size_t skip = weightOffset % page;
        size_t length = rounded(skip + weightBytes, page);
        size_t inputBytes = rounded(K * sizeof(float), page);
        size_t outputBytes = rounded(Rows * sizeof(float), page);
        if (InputOffset % page || OutputOffset % page || InputOffset + inputBytes > OutputOffset ||
            OutputOffset + outputBytes > MailboxBytes) return failure("Unsupported mailbox page size", nil);
        void *weights = mapFile(argv[1], weightOffset - (off_t)skip, length, PROT_READ);
        uint8_t *mailbox = mapFile(argv[2], 0, MailboxBytes, PROT_READ | PROT_WRITE);
        id<MTLBuffer> tensor = [device newBufferWithBytesNoCopy:weights length:length
                                                       options:MTLResourceStorageModeShared deallocator:nil];
        id<MTLBuffer> input = [device newBufferWithBytesNoCopy:mailbox + InputOffset length:inputBytes
                                                      options:MTLResourceStorageModeShared deallocator:nil];
        id<MTLBuffer> output = [device newBufferWithBytesNoCopy:mailbox + OutputOffset length:outputBytes
                                                       options:MTLResourceStorageModeShared deallocator:nil];
        if (!tensor || !input || !output) return failure("Cannot wrap mapped memory in Metal buffers", nil);

        _Atomic(uint32_t) *ready = (void *)mailbox;
        _Atomic(uint32_t) *sequence = (void *)(mailbox + 64);
        _Atomic(uint32_t) *completed = (void *)(mailbox + 128);
        const uint32_t columns = K, rows = Rows;
        uint32_t last = 0;
        unsigned idle = 0;
        if (getppid() != parent) return failure("Launcher exited", nil);
        atomic_store_explicit(ready, ReadyMagic, memory_order_release);
        if (printf("READY %s\n", device.name.UTF8String) < 0 || fflush(stdout) != 0) {
            atomic_store_explicit(ready, 0, memory_order_release);
            perror("READY");
            return EXIT_FAILURE;
        }
        while (getppid() == parent) {
            uint32_t job = atomic_load_explicit(sequence, memory_order_acquire);
            if (job == last) {
                if (idle < 2048) {
                    ++idle;
                    usleep(100);
                } else {
                    usleep(2000);
                }
                continue;
            }
            idle = 0;
            @autoreleasepool {
                id<MTLCommandBuffer> command = [queue commandBuffer];
                id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
                if (!encoder) {
                    atomic_store_explicit(ready, 0, memory_order_release);
                    return failure("Cannot create Metal compute encoder", command.error);
                }
                if (prepare) {
                    [encoder setComputePipelineState:prepare];
                    [encoder setBuffer:input offset:0 atIndex:0];
                    [encoder setBuffer:scratch offset:0 atIndex:1];
                    [encoder dispatchThreadgroups:MTLSizeMake(K / Lanes, 1, 1)
                            threadsPerThreadgroup:MTLSizeMake(Lanes, 1, 1)];
                    [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
                }
                [encoder setComputePipelineState:project];
                [encoder setBuffer:tensor offset:skip atIndex:0];
                [encoder setBuffer:(prepare ? scratch : input) offset:0 atIndex:1];
                [encoder setBuffer:output offset:0 atIndex:2];
                [encoder setBytes:&columns length:sizeof(columns) atIndex:3];
                [encoder setBytes:&rows length:sizeof(rows) atIndex:4];
                [encoder dispatchThreadgroups:MTLSizeMake(Rows * Lanes / GroupSize, 1, 1)
                        threadsPerThreadgroup:MTLSizeMake(GroupSize, 1, 1)];
                [encoder endEncoding];
                [command commit];
                [command waitUntilCompleted];
                if (command.status != MTLCommandBufferStatusCompleted) {
                    atomic_store_explicit(ready, 0, memory_order_release);
                    return failure("Metal projection failed", command.error);
                }
                atomic_store_explicit(completed, job, memory_order_release);
                last = job;
            }
        }
        atomic_store_explicit(ready, 0, memory_order_release);
        return failure("Launcher exited", nil);
    }
}
