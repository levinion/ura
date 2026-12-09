#pragma once

// Unified descriptor access for both binding models.
//
// HIERRO_BINDLESS_SET is defined by cmake/HierroSlang.cmake for the
// *.bindless.spv variant. Without it the shader uses VK_EXT_descriptor_heap
// untyped pointers, matching the native heap backend.
#ifdef HIERRO_BINDLESS_SET
[[vk::binding(0, 0)]] Texture2D<float4> hierro_sampled_images[];
[[vk::binding(0, 0)]] TextureCube<float4> hierro_sampled_cubes[];
[[vk::binding(1, 0)]] RWTexture2D<float4> hierro_storage_images[];
[[vk::binding(2, 0)]] SamplerState hierro_samplers[];

Texture2D<float4> hierro_texture(uint idx) {
  return hierro_sampled_images[NonUniformResourceIndex(idx)];
}
TextureCube<float4> hierro_texture_cube(uint idx) {
  return hierro_sampled_cubes[NonUniformResourceIndex(idx)];
}
RWTexture2D<float4> hierro_storage_image(uint idx) {
  return hierro_storage_images[NonUniformResourceIndex(idx)];
}
SamplerState hierro_sampler(uint idx) {
  return hierro_samplers[NonUniformResourceIndex(idx)];
}
#else
Texture2D<float4> hierro_texture(uint idx) {
  return (DescriptorHandle<Texture2D<float4>>)idx;
}
TextureCube<float4> hierro_texture_cube(uint idx) {
  return (DescriptorHandle<TextureCube<float4>>)idx;
}
RWTexture2D<float4> hierro_storage_image(uint idx) {
  return (DescriptorHandle<RWTexture2D<float4>>)idx;
}
SamplerState hierro_sampler(uint idx) {
  return (DescriptorHandle<SamplerState>)idx;
}
#endif
