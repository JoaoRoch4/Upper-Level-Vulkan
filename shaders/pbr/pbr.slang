// Physically based light, for every graphics API vkl draws with: the sums a
// skin's pixel needs, with no binding and no block of their own. A shader
// imports the module and passes what it bound:
//
//   import pbr;
//   ...
//   pbr::Skin skin = { ... };
//   return pbr::shown(pbr::lit(skin, light, to_eye, sun, place_map), 1.0);
//
// renderer.slang, beside it, is pbr::Renderer's; Owl 3D's walls are another.
module pbr;

namespace pbr
{
    public static const float pi = 3.14159265;

    /** What lights a point: one lamp far away, and a place all around. */
    public struct Light
    {
        public float3 to_sun;
        public float3 sunlight;   ///< What a white wall facing it sends back
        public float4 wall[9];    ///< What one sends back from the rest of the place, by where it faces (wallFacing)
    };

    /** A point of a skin, with every picture read. */
    public struct Skin
    {
        public float3 paint;      ///< Linear
        public float3 normal;     ///< Bumps and all
        public float3 even;       ///< Without them
        public float  rough;
        public float  metal;
        public float  open;       ///< Ambient occlusion: 1, nothing in the way
        public float  opaque;     ///< Below 1, some of its own color goes through; what it mirrors stays
    };

    // ── What a place sends (its HDRI's picture and its nine terms) ──

    public static const float brightest = 16.0;   ///< The most a texel holds
    public static const float roughest  = 5.0;    ///< The picture's last level

    /** What a matte white wall facing n sends back, the sun aside. */
    public float3 wallFacing(float4 wall[9], float3 n)
    {
        float3 light = wall[0].rgb + wall[1].rgb * n.y + wall[2].rgb * n.z + wall[3].rgb * n.x
                     + wall[4].rgb * (n.x * n.y) + wall[5].rgb * (n.y * n.z) + wall[6].rgb * (3.0 * n.z * n.z - 1.0)
                     + wall[7].rgb * (n.x * n.z) + wall[8].rgb * (n.x * n.x - n.y * n.y);
        return max(light, 0.0);
    }

    /** Where the light from there is in the place's picture: two turns side by side, straight up on top. */
    public float2 spotOf(float3 to)
    {
        return float2(0.5 + 0.25 * atan2(to.x, -to.z) / pi, acos(clamp(to.y, -1.0, 1.0)) / pi);
    }

    public float3 lightIn(float4 texel)
    {
        float3 root = texel.rgb * texel.a;
        return root * root * brightest;
    }

    // ── What a skin sends on ──

    /** GGX: how many of the skin's tiny mirrors face halfway to the lamp. */
    public float facingShare(float n_h, float a)
    {
        float a2 = a * a;
        float d  = n_h * n_h * (a2 - 1.0) + 1.0;
        return a2 / (pi * d * d);
    }

    /** Smith: how many aren't hidden by the others, over 4 n_l n_v. */
    public float visibleShare(float n_l, float n_v, float a)
    {
        float a2 = a * a;
        return 0.5 / max(n_l * sqrt(n_v * n_v * (1.0 - a2) + a2) + n_v * sqrt(n_l * n_l * (1.0 - a2) + a2), 1e-4);
    }

    /** Fresnel, by Schlick: seen edge on, everything is a mirror. */
    public float3 mirrored(float3 straight_on, float cosine)
    {
        return straight_on + (1.0 - straight_on) * pow(1.0 - cosine, 5.0);
    }

    /** The three of them over the whole place (Karis's fit for phones). */
    public float3 mirroredPlace(float3 straight_on, float rough, float n_v)
    {
        float4 r = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
        float  k = min(r.x * r.x, exp2(-9.28 * n_v)) * r.x + r.y;
        return straight_on * (-1.04 * k + r.z) + (1.04 * k + r.w);
    }

    /** The light skin sends to the eye. sun: how much of the lamp reaches it (sunAt, reliefSun). */
    public float3 lit(Skin skin, Light light, float3 to_eye, float sun, Sampler2D place_map)
    {
        float3 l    = light.to_sun;
        float3 h    = normalize(l + to_eye);
        float  n_l  = max(dot(skin.normal, l), 0.0);
        float  n_v  = max(dot(skin.normal, to_eye), 1e-3);
        float  a    = skin.rough * skin.rough;
        // A bump sees no lamp that is behind the face it sits on
        float3 arrives = light.sunlight * n_l * saturate(dot(skin.even, l) * 8.0) * sun;

        float3 straight_on = lerp(float3(0.04), skin.paint, skin.metal);
        float3 of_place    = mirroredPlace(straight_on, skin.rough, n_v);
        float3 matte       = skin.paint * (1.0 - skin.metal) * (1.0 - of_place) * skin.opaque;
        float3 of_sun      = mirrored(straight_on, max(dot(h, to_eye), 0.0))
                           * (pi * facingShare(max(dot(skin.normal, h), 0.0), a) * visibleShare(n_l, n_v, a));
        float3 sent = (matte + of_sun) * arrives;
        // A rough skin mirrors more from where it faces
        float3 back = normalize(lerp(reflect(-to_eye, skin.normal), skin.normal, a * a));
        return sent + (matte * wallFacing(light.wall, skin.normal)
                       + of_place * lightIn(place_map.SampleLevel(spotOf(back), skin.rough * roughest))) * skin.open;
    }

    /** Linear light to the screen's code, bright spots near white and never cut; premultiplied by alpha. */
    public float4 shown(float3 light, float alpha)
    {
        return float4(pow(1.0 - exp(-light), float3(1.0 / 2.2)), alpha);
    }

    /** The normal a map's texel stands for. v is the way up its picture. */
    public float3 bumped(float3 texel, float steeper, float3 u, float3 v, float3 n)
    {
        float3 bump = texel * 2.0 - 1.0;
        bump.xy *= steeper;
        return normalize(n * bump.z + u * bump.x + v * bump.y);
    }

    // ── Ambient occlusion: a picture's red ──

    public float levelOf(float2 right, float2 down, float2 size)
    {
        return max(0.5 * log2(max(dot(right * size, right * size), dot(down * size, down * size))), 0.0);
    }

    /** How open the place is around spot, no finer than side texels across; 0: open all around. whole: the red already read there. */
    public float openAt(Sampler2D occlusion, float whole, float2 spot, float2 right, float2 down, float side)
    {
        if (side <= 0.0) return 1.0;
        float2 size;
        occlusion.GetDimensions(size.x, size.y);
        float least = log2(size.x / side);
        return least > levelOf(right, down, size) ? occlusion.SampleLevel(spot, least).r : whole;
    }

    // ── A relief: heights under a flat skin, in one channel of a picture that repeats ──

    /** What a relief is seen through, in the skin's own frame: right, up and out of it. */
    public struct Relief
    {
        public float2 spot;     ///< On the pictures, their top at 0
        public float  deep;     ///< From the lowest to the skin, in the pictures' own width
        public float  level;    ///< Of the heights' picture, for this pixel (levelOf)
    };

    public float heightAt(Sampler2D heights, float2 at, float level) { return heights.SampleLevel(frac(at), level).b; }

    /** Where the ray to the eye comes from, on the pictures: steps down to under the relief, then a line between the last two. */
    public float2 reliefAt(Sampler2D heights, Relief relief, float3 to_eye)
    {
        int    steps = int(lerp(28.0, 10.0, to_eye.z));
        float  each  = 1.0 / float(steps);
        float2 by    = float2(-to_eye.x, to_eye.y) / max(to_eye.z, 0.2) * relief.deep * each;
        float2 at    = relief.spot;
        float  ray   = 1.0;
        float  skin  = heightAt(heights, at, relief.level);
        float  over  = ray - skin;
        for (int i = 0; i < steps && ray > skin; ++i)
        {
            over  = ray - skin;
            at   += by;
            ray  -= each;
            skin  = heightAt(heights, at, relief.level);
        }
        float under = skin - ray;
        return at - by * saturate(under / max(under + over, 1e-4));
    }

    /** How much of the sun gets down to at, 0 to 1: less, the higher the relief on its way stands over it. */
    public float reliefSun(Sampler2D heights, Relief relief, float2 at, float3 to_sun)
    {
        static const int steps = 10;
        float  from = heightAt(heights, at, relief.level);
        float2 by   = float2(to_sun.x, -to_sun.y) / max(to_sun.z, 0.15) * relief.deep;
        float  most = 0.0;
        for (int i = 1; i <= steps; ++i)
        {
            float up = (1.0 - from) * float(i) / float(steps);
            most     = max(most, heightAt(heights, at + by * up, relief.level) - from - up);
        }
        return 1.0 - smoothstep(0.02, 0.22, most);
    }

    // ── Shadows: how far the lamp sees, in the three bytes any API can draw into ──

    public float4 packed(float far)
    {
        float3 code = frac(saturate(far) * 0.99999 * float3(1.0, 255.0, 65025.0));
        code.xy -= code.yz / 255.0;
        return float4(code, 1.0);
    }

    public float unpacked(float4 texel) { return dot(texel.rgb, float3(1.0, 1.0 / 255.0, 1.0 / 65025.0)); }

    /** An OpenGL position (y up, depth -1 to 1) as Vulkan's; vkc makes it OpenGL's again. */
    public float4 clipOf(float4 gl) { return float4(gl.x, -gl.y, 0.5 * (gl.z + gl.w), gl.w); }

    /** place as the lamp sees it, for a vertex: seen is -1 to 1 with y up, its depth 0 to 1. */
    public float4 sunClip(float4 seen) { return float4(seen.x, -seen.y, seen.z, 1.0); }

    /**
     * How much of the lamp reaches a point, 0 to 1: four by four texels of
     * what it sees, the outer ones by how much of them is within, so an edge
     * moves smoothly. rows: 1 where a drawn picture's first row is its bottom
     * (OpenGL), -1 where it is its top (Vulkan).
     */
    public float sunAt(Sampler2D sun_map, float4x4 sun_from_world, float rows, float3 place, float3 even, float3 to_sun)
    {
        float2 size;
        sun_map.GetDimensions(size.x, size.y);
        // Off the skin by a texel or a few, more where the lamp grazes it: no skin shades itself
        float  wide  = 2.0 / (size.x * length(sun_from_world[0].xyz));
        float  graze = 1.0 - saturate(dot(even, to_sun));
        float4 seen  = mul(sun_from_world, float4(place + even * wide * (1.4 + 3.3 * graze), 1.0));
        float2 texel = (0.5 + 0.5 * seen.xy * float2(1.0, rows)) * size - 0.5;
        float2 base  = floor(texel);
        float2 part  = texel - base;
        float  light = 0.0;
        for (int y = -1; y <= 2; ++y)
            for (int x = -1; x <= 2; ++x)
            {
                int2   at    = clamp(int2(base) + int2(x, y), int2(0), int2(size) - 1);
                float2 share = float2(x == -1 ? 1.0 - part.x : (x == 2 ? part.x : 1.0),
                                      y == -1 ? 1.0 - part.y : (y == 2 ? part.y : 1.0));
                light += share.x * share.y * step(seen.z, unpacked(sun_map.Load(int3(at, 0))));
            }
        return light / 9.0;
    }
}
