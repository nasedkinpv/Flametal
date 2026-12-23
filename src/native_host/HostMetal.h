#pragma once
// Metal 4 helpers the host core's parts share (HostRenderer.mm, HostShadows.mm).
#import <Metal/Metal.h>

namespace native_host {

inline MTL4LibraryFunctionDescriptor* shaderFunction(id<MTLLibrary> library, NSString* name) {
    MTL4LibraryFunctionDescriptor* d = [[MTL4LibraryFunctionDescriptor alloc] init];
    d.library = library;
    d.name = name;
    return d;
}

// `name` with its function constant 0 (bool) set: the mesh shaders' relief.
inline MTL4SpecializedFunctionDescriptor* specializedFunction(id<MTLLibrary> library, NSString* name, bool constant0, NSUInteger index = 0) {
    MTL4SpecializedFunctionDescriptor* d = [[MTL4SpecializedFunctionDescriptor alloc] init];
    d.functionDescriptor = shaderFunction(library, name);
    MTLFunctionConstantValues* values = [[MTLFunctionConstantValues alloc] init];
    [values setConstantValue:&constant0 type:MTLDataTypeBool atIndex:index];
    d.constantValues = values;
    return d;
}

inline id<MTLLibrary> newShaderLibrary(id<MTL4Compiler> compiler, const char* source, NSError** error) {
    MTL4LibraryDescriptor* d = [[MTL4LibraryDescriptor alloc] init];
    d.source = @(source);
    return [compiler newLibraryWithDescriptor:d error:error];
}

// What a pass's shaders read: buffers by address, textures and samplers by
// resource id. An encoder takes the table's values as they are at each draw
// or dispatch, so one table serves a pass in every frame.
inline id<MTL4ArgumentTable> newArgumentTable(id<MTLDevice> device, NSUInteger buffers, NSUInteger textures, NSUInteger samplers) {
    MTL4ArgumentTableDescriptor* d = [[MTL4ArgumentTableDescriptor alloc] init];
    d.maxBufferBindCount = buffers;
    d.maxTextureBindCount = textures;
    d.maxSamplerStateBindCount = samplers;
    d.initializeBindings = YES;
    return [device newArgumentTableWithDescriptor:d error:nil];
}

// A texture passes draw into (and, with `read`, later passes sample).
// Memoryless: never stored, so on a tile-based GPU it needs no memory at all.
inline id<MTLTexture> newTarget(id<MTLDevice> device, MTLPixelFormat format, NSUInteger width, NSUInteger height, MTLTextureUsage usage,
                                MTLStorageMode storage = MTLStorageModePrivate, NSUInteger samples = 1) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
    d.textureType = samples > 1 ? MTLTextureType2DMultisample : MTLTextureType2D;
    d.sampleCount = samples;
    d.usage = usage;
    d.storageMode = storage;
    return [device newTextureWithDescriptor:d];
}

// Metal 4 tracks no resources: a pass that reads what an earlier pass wrote
// says so.
inline void waitFor(id<MTL4CommandEncoder> encoder, MTLStages written, MTLStages reading) {
    [encoder barrierAfterQueueStages:written beforeStages:reading visibilityOptions:MTL4VisibilityOptionDevice];
}

}  // namespace native_host
