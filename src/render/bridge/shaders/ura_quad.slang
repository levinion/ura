#include "hierro_bindless.slang"

struct QuadInstance {
  float4 dst;
  float4 color;
  float4 transform; // center x/y, cos, sin
  float2 uv0;
  float2 uvx;
  float2 uvy;
  float2 tex_size;
  uint tex_index;
  uint samp_index;
  uint flags;
  uint pad0;
};

struct Push {
  QuadInstance* instances;
  uint width;
  uint height;
  uint first;
};

[[vk::push_constant]] Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : TEXCOORD1;
  nointerpolation float2 tex_size : TEXCOORD2;
  nointerpolation uint tex_index : TEXCOORD3;
  nointerpolation uint samp_index : TEXCOORD4;
  nointerpolation uint flags : TEXCOORD5;
};

[shader("vertex")] VSOut vertMain(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
  QuadInstance inst = push.instances[push.first + iid];
  float2 local = float2(0.0, 0.0);
  uint corner = vid % 6u;
  if (corner == 0u || corner == 3u) {
    local = float2(0.0, 0.0);
  } else if (corner == 1u) {
    local = float2(1.0, 0.0);
  } else if (corner == 2u || corner == 4u) {
    local = float2(1.0, 1.0);
  } else {
    local = float2(0.0, 1.0);
  }
  float2 pixel = inst.dst.xy + local * inst.dst.zw;
  float2 relative = pixel - inst.transform.xy;
  float c = inst.transform.z;
  float s = inst.transform.w;
  pixel = inst.transform.xy
    + float2(relative.x * c - relative.y * s, relative.x * s + relative.y * c);
  VSOut output;
  output.pos = float4(
    pixel.x / float(push.width) * 2.0 - 1.0,
    pixel.y / float(push.height) * 2.0 - 1.0,
    0.0,
    1.0
  );
  float2 uv = inst.uv0 + local.x * inst.uvx + local.y * inst.uvy;
  if ((inst.flags & 4u) != 0u) {
    uv = (floor(uv * inst.tex_size) + 0.5) / inst.tex_size;
  }
  output.uv = uv;
  output.color = inst.color;
  output.tex_size = inst.tex_size;
  output.tex_index = inst.tex_index;
  output.samp_index = inst.samp_index;
  output.flags = inst.flags;
  return output;
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  if ((input.flags & 1u) != 0u) {
    return input.color;
  }
  float4 texel = hierro_texture(input.tex_index).Sample(hierro_sampler(input.samp_index), input.uv);
  if ((input.flags & 2u) != 0u) {
    texel.a = 1.0;
  }
  return float4(texel.rgb * input.color.a, texel.a * input.color.a);
}
