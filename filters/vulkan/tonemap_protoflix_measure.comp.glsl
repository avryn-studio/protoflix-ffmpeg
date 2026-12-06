/*
 * The scene peak's sample for tonemap_protoflix_vulkan.
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

/*
 * As the processor's measure_slice and the CUDA kernel: every fourth pixel of
 * every fourth row, the strongest R'G'B' channel's PQ code in 1024 bins, and
 * the sum of the codes. Counted in the workgroup first, then added to the
 * frame's.
 */

#pragma shader_stage(compute)

#extension GL_EXT_shader_image_load_formatted : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require

layout (local_size_x_id = 253, local_size_y_id = 254, local_size_z_id = 255) in;

layout (set = 0, binding = 0) uniform readonly image2D in_img[];
layout (set = 0, binding = 1, scalar) buffer hist_buf {
    uint sum;
    uint hist[1024];
};

layout (push_constant, scalar) uniform pushConstants {
    float white;
    int mode;
    int width;
    int height;
    float lin;
    int chroma;
    int p010;
};

shared uint lhist[1024];
shared uint lsum;

float code10(float v)
{
    return float(uint(v * 65535.0 + 0.5) >> 6);
}

void main()
{
    const uint n = gl_WorkGroupSize.x * gl_WorkGroupSize.y;
    for (uint i = gl_LocalInvocationIndex; i < 1024; i += n)
        lhist[i] = 0;
    if (gl_LocalInvocationIndex == 0)
        lsum = 0;
    barrier();

    const ivec2 p = 4 * ivec2(gl_GlobalInvocationID.xy);
    if (p.x < width && p.y < height) {
        const float y = (code10(imageLoad(in_img[0], p).r) - 64.0) / 876.0;
        const vec2 uv = imageLoad(in_img[1], p >> 1).rg;
        const float cb = code10(uv.r) / 896.0 - 512.0 / 896.0, cr = code10(uv.g) / 896.0 - 512.0 / 896.0;
        const float r = y + 1.4746 * cr, g = y - 0.164553 * cb - 0.571353 * cr, b = y + 1.8814 * cb;
        const uint m = uint(clamp(int(max(max(r, g), b) * 1023.0 + 0.5), 0, 1023));
        atomicAdd(lhist[m], 1u);
        atomicAdd(lsum, m);
    }
    barrier();

    for (uint i = gl_LocalInvocationIndex; i < 1024; i += n)
        if (lhist[i] != 0)
            atomicAdd(hist[i], lhist[i]);
    if (gl_LocalInvocationIndex == 0)
        atomicAdd(sum, lsum);
}
