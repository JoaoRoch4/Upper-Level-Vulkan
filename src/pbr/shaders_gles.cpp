// Written by python build.py --pbr from shaders/pbr/*.slang: change those.
#include <pbr/pbr.hpp>

namespace pbr::detail
{
    auto gles_text(std::string_view entry) -> std::string_view
    {
        if (entry == "skinVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg push Item_std430 23 128
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member middle_x 104 4
// vkg member middle_y 108 4
// vkg member middle_z 112 4
// vkg member half_x 116 4
// vkg member half_y 120 4
// vkg member half_z 124 4
#version 310 es

struct _Array_std430_vector_float_4_3
{
    vec4 data[3];
};

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

layout(binding = 3, std140) uniform Scene_std140
{
    layout(row_major) mat4 clip_from_world;
    layout(row_major) mat4 world_from_model;
    layout(row_major) mat4 sun_from_world;
    vec4 eye;
    vec4 to_sun;
    vec4 sunlight;
    _Array_std140_vector_float_4_9 wall;
    float reach;
    float paler;
    float relief;
    float rows;
    float shadows;
    float occlusion;
    float bumps;
    float unused;
} scene;

layout(binding = 23, std140) uniform Item_std430
{
    _Array_std430_vector_float_4_3 place;
    vec4 tint;
    vec4 laid;
    float reach;
    float rough;
    float metal;
    float glow;
    float clear;
    float bumps;
    float middle_x;
    float middle_y;
    float middle_z;
    float half_x;
    float half_y;
    float half_z;
} item;

layout(location = 0) in vec4 corner_at;
layout(location = 1) in vec4 corner_normal;
layout(location = 2) in vec4 corner_tangent;
layout(location = 3) in vec2 corner_uv;
layout(location = 0) out vec3 entryPointParam_skinVertex_place;
layout(location = 1) out vec3 entryPointParam_skinVertex_facing;
layout(location = 2) out vec4 entryPointParam_skinVertex_along;
layout(location = 3) out vec3 entryPointParam_skinVertex_spot;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1510 = vec4(corner_at.xyz * item.reach, 1.0);
    vec3 _1522 = vec3(dot(item.place.data[0], _1510), dot(item.place.data[1], _1510), dot(item.place.data[2], _1510));
    vec4 _1499 = vec4(_1522, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1529 = _1499.w;
    gl_Position = vec4(_1499.x, -_1499.y, 0.5 * (_1499.z + _1529), _1529);
    entryPointParam_skinVertex_place = _1522;
    entryPointParam_skinVertex_facing = corner_normal.xyz * mat3(cross(item.place.data[1].xyz, item.place.data[2].xyz), cross(item.place.data[2].xyz, item.place.data[0].xyz), cross(item.place.data[0].xyz, item.place.data[1].xyz));
    entryPointParam_skinVertex_along = vec4(corner_tangent.xyz * mat3(item.place.data[0].xyz, item.place.data[1].xyz, item.place.data[2].xyz), corner_tangent.w);
    entryPointParam_skinVertex_spot = vec3((corner_uv * item.laid.xy) + item.laid.zw, corner_at.w * item.tint.w);
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    gl_Position.y = -gl_Position.y;
}

)gles";
        if (entry == "ownVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg push Item_std430 23 128
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member middle_x 104 4
// vkg member middle_y 108 4
// vkg member middle_z 112 4
// vkg member half_x 116 4
// vkg member half_y 120 4
// vkg member half_z 124 4
#version 310 es

struct _Array_std430_vector_float_4_3
{
    vec4 data[3];
};

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

layout(binding = 3, std140) uniform Scene_std140
{
    layout(row_major) mat4 clip_from_world;
    layout(row_major) mat4 world_from_model;
    layout(row_major) mat4 sun_from_world;
    vec4 eye;
    vec4 to_sun;
    vec4 sunlight;
    _Array_std140_vector_float_4_9 wall;
    float reach;
    float paler;
    float relief;
    float rows;
    float shadows;
    float occlusion;
    float bumps;
    float unused;
} scene;

layout(binding = 23, std140) uniform Item_std430
{
    _Array_std430_vector_float_4_3 place;
    vec4 tint;
    vec4 laid;
    float reach;
    float rough;
    float metal;
    float glow;
    float clear;
    float bumps;
    float middle_x;
    float middle_y;
    float middle_z;
    float half_x;
    float half_y;
    float half_z;
} item;

layout(location = 0) in vec4 corner_at;
layout(location = 1) in vec4 corner_normal;
layout(location = 2) in vec4 corner_tangent;
layout(location = 3) in vec2 corner_uv;
layout(location = 0) out vec3 entryPointParam_ownVertex_place;
layout(location = 1) out vec3 entryPointParam_ownVertex_facing;
layout(location = 2) out vec4 entryPointParam_ownVertex_along;
layout(location = 3) out vec3 entryPointParam_ownVertex_spot;
layout(location = 4) out vec3 entryPointParam_ownVertex_own;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1602 = vec4(corner_at.xyz * item.reach, 1.0);
    vec3 _1614 = vec3(dot(item.place.data[0], _1602), dot(item.place.data[1], _1602), dot(item.place.data[2], _1602));
    vec4 _1591 = vec4(_1614, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1621 = _1591.w;
    gl_Position = vec4(_1591.x, -_1591.y, 0.5 * (_1591.z + _1621), _1621);
    entryPointParam_ownVertex_place = _1614;
    entryPointParam_ownVertex_facing = corner_normal.xyz * mat3(cross(item.place.data[1].xyz, item.place.data[2].xyz), cross(item.place.data[2].xyz, item.place.data[0].xyz), cross(item.place.data[0].xyz, item.place.data[1].xyz));
    entryPointParam_ownVertex_along = vec4(corner_tangent.xyz * mat3(item.place.data[0].xyz, item.place.data[1].xyz, item.place.data[2].xyz), corner_tangent.w);
    entryPointParam_ownVertex_spot = vec3((corner_uv * item.laid.xy) + item.laid.zw, corner_at.w * item.tint.w);
    entryPointParam_ownVertex_own = (corner_at.xyz * item.reach) + vec3(item.middle_x, item.middle_y, item.middle_z);
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    gl_Position.y = -gl_Position.y;
}

)gles";
        if (entry == "skinFragment") return R"gles(// vkg 1
// vkg stage fragment
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg binding arm_map texture 2 -
// vkg binding sun_map texture 5 -
// vkg binding color_map texture 0 -
// vkg binding normal_map texture 1 -
// vkg binding place_map texture 4 -
// vkg push Item_std430 23 128
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member middle_x 104 4
// vkg member middle_y 108 4
// vkg member middle_z 112 4
// vkg member half_x 116 4
// vkg member half_y 120 4
// vkg member half_z 124 4
#version 310 es
precision highp float;
precision highp int;

struct _Array_std430_vector_float_4_3
{
    vec4 data[3];
};

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

layout(binding = 3, std140) uniform Scene_std140
{
    layout(row_major) mat4 clip_from_world;
    layout(row_major) mat4 world_from_model;
    layout(row_major) mat4 sun_from_world;
    vec4 eye;
    vec4 to_sun;
    vec4 sunlight;
    _Array_std140_vector_float_4_9 wall;
    float reach;
    float paler;
    float relief;
    float rows;
    float shadows;
    float occlusion;
    float bumps;
    float unused;
} scene;

layout(binding = 23, std140) uniform Item_std430
{
    _Array_std430_vector_float_4_3 place;
    vec4 tint;
    vec4 laid;
    float reach;
    float rough;
    float metal;
    float glow;
    float clear;
    float bumps;
    float middle_x;
    float middle_y;
    float middle_z;
    float half_x;
    float half_y;
    float half_z;
} item;

layout(binding = 2) uniform highp sampler2D arm_map;
layout(binding = 5) uniform highp sampler2DShadow sun_map;
layout(binding = 0) uniform highp sampler2D color_map;
layout(binding = 1) uniform highp sampler2D normal_map;
layout(binding = 4) uniform highp sampler2D place_map;

layout(location = 0) in vec3 from_place;
layout(location = 1) in vec3 from_facing;
layout(location = 2) in vec4 from_along;
layout(location = 3) in vec3 from_spot;
layout(location = 0) out vec4 entryPointParam_skinFragment;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec3 _2645 = from_place;
    vec3 _2646 = from_facing;
    vec4 _2647 = from_along;
    float _1650;
    if (gl_FrontFacing)
    {
        _1650 = 1.0;
    }
    else
    {
        _1650 = -1.0;
    }
    vec3 _1655 = normalize(_2646) * _1650;
    vec3 _1663 = normalize(_2647.xyz - (_1655 * dot(_2647.xyz, _1655)));
    vec3 _1668 = cross(_1655, _1663) * (_2647.w * _1650);
    vec3 _1676 = normalize(scene.eye.xyz - _2645);
    float _1682 = dot(_1655, _1676);
    float _1684 = dot(_1655, scene.to_sun.xyz);
    vec2 _1688 = dFdx(from_spot.xy);
    vec2 _1691 = dFdy(from_spot.xy);
    vec2 spot;
    float sun_1;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _2875 = size;
        _2875.x = float(_vecSize.x);
        _2875.y = float(_vecSize.y);
        size = _2875;
        float _417 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _1682);
        vec2 _1694 = _1688 * _2875;
        float _1695 = dot(_1694, _1694);
        vec2 _1696 = _1691 * _2875;
        float _1697 = dot(_1696, _1696);
        float _1700 = 0.5 * log2(isnan(_1697) ? _1695 : (isnan(_1695) ? _1697 : max(_1695, _1697)));
        float _1701 = isnan(0.0) ? _1700 : (isnan(_1700) ? 0.0 : max(_1700, 0.0));
        int _1713 = int(mix(28.0, 10.0, _1682));
        float _1715 = 1.0 / float(_1713);
        vec2 _1726 = ((vec2(-dot(_1676, _1663), dot(_1676, _1668)) / vec2(isnan(0.20000000298023223876953125) ? _1682 : (isnan(_1682) ? 0.20000000298023223876953125 : max(_1682, 0.20000000298023223876953125)))) * _417) * _1715;
        vec4 _1733 = textureLod(arm_map, fract(from_spot.xy), _1701);
        float _1735 = _1733.z;
        float _1738;
        float _1739;
        float _1741;
        vec2 _1742;
        _1738 = _1735;
        _1739 = 1.0 - _1735;
        _1741 = 1.0;
        _1742 = from_spot.xy;
        float _1754;
        vec2 _1755;
        float _1756;
        float _1761;
        int _1764;
        int _1740 = 0;
        for (;;)
        {
            bool _1751;
            if (_1740 < _1713)
            {
                _1751 = _1741 > _1738;
            }
            else
            {
                _1751 = false;
            }
            if (!_1751)
            {
                break;
            }
            _1754 = _1741 - _1738;
            _1755 = _1742 + _1726;
            _1756 = _1741 - _1715;
            _1761 = textureLod(arm_map, fract(_1755), _1701).z;
            _1764 = _1740 + 1;
            _1738 = _1761;
            _1739 = _1754;
            _1740 = _1764;
            _1741 = _1756;
            _1742 = _1755;
            continue;
        }
        float _1767 = _1738 - _1741;
        float _1768 = _1767 + _1739;
        vec2 _1773 = _1742 - (_1726 * clamp(_1767 / (isnan(9.9999997473787516355514526367188e-05) ? _1768 : (isnan(_1768) ? 9.9999997473787516355514526367188e-05 : max(_1768, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float _2659 = _1684;
        bool _1785;
        if (scene.shadows > 0.0)
        {
            _1785 = _2659 > 0.0;
        }
        else
        {
            _1785 = false;
        }
        float sun;
        if (_1785)
        {
            vec4 _1792 = textureLod(arm_map, fract(_1773), _1701);
            float _1794 = _1792.z;
            vec2 _1805 = (vec2(dot(scene.to_sun.xyz, _1663), -dot(scene.to_sun.xyz, _1668)) / vec2(isnan(0.1500000059604644775390625) ? _1684 : (isnan(_1684) ? 0.1500000059604644775390625 : max(_1684, 0.1500000059604644775390625)))) * _417;
            float _1807;
            _1807 = 0.0;
            float _1828;
            int _1831;
            int _1808 = 1;
            for (;;)
            {
                if (!(_1808 <= 10))
                {
                    break;
                }
                float _1818 = ((1.0 - _1794) * float(_1808)) * 0.100000001490116119384765625;
                float _1827 = (textureLod(arm_map, fract(_1773 + (_1805 * _1818)), _1701).z - _1794) - _1818;
                _1828 = isnan(_1827) ? _1807 : (isnan(_1807) ? _1827 : max(_1807, _1827));
                _1831 = _1808 + 1;
                _1807 = _1828;
                _1808 = _1831;
                continue;
            }
            sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1807);
        }
        else
        {
            sun = 1.0;
        }
        spot = fract(_1773);
        sun_1 = sun;
    }
    else
    {
        spot = from_spot.xy;
        sun_1 = 1.0;
    }
    vec3 _2666 = from_place;
    vec3 _2668 = _1655;
    vec3 _2669 = scene.to_sun.xyz;
    float _2670 = _1684;
    bool _1865;
    if (scene.shadows > 0.0)
    {
        _1865 = _2670 > 0.0;
    }
    else
    {
        _1865 = false;
    }
    float _1853;
    if (_1865)
    {
        uvec2 _1873 = uvec2(textureSize(sun_map, 0));
        vec2 _1866;
        vec2 _2879 = _1866;
        _2879.x = float(_1873.x);
        _2879.y = float(_1873.y);
        _1866 = _2879;
        vec4 _1894 = vec4(_2666 + ((_2668 * (2.0 / (_2879.x * length(spvWorkaroundRowMajor(scene.sun_from_world)[0].xyz)))) * (1.39999997615814208984375 + (3.2999999523162841796875 * (1.0 - clamp(dot(_2668, _2669), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        vec2 _1904 = ((vec2(0.5) + ((_1894.xy * 0.5) * vec2(1.0, scene.rows))) * _2879) - vec2(0.5);
        vec2 _1905 = floor(_1904);
        vec2 _1906 = _1904 - _1905;
        float _1908 = clamp(_1894.z, 0.0, 1.0);
        vec2 _1910 = vec2(2.0) - _1906;
        vec2 _1912 = vec2(1.0) + _1906;
        vec2 _1919 = ((_1905 - vec2(0.5)) + (vec2(1.0) / _1910)) / _2879;
        vec2 _1925 = ((_1905 + vec2(1.5)) + (_1906 / _1912)) / _2879;
        float _1926 = _1910.x;
        float _1927 = _1910.y;
        float _1932 = _1912.x;
        float _1941 = _1912.y;
        _1853 = (((((_1926 * _1927) * textureLod(sun_map, vec3(_1919, _1908), 0.0)) + ((_1932 * _1927) * textureLod(sun_map, vec3(vec2(_1925.x, _1919.y), _1908), 0.0))) + ((_1926 * _1941) * textureLod(sun_map, vec3(vec2(_1919.x, _1925.y), _1908), 0.0))) + ((_1932 * _1941) * textureLod(sun_map, vec3(_1925, _1908), 0.0))) * 0.111111111938953399658203125;
    }
    else
    {
        _1853 = 1.0;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1688, _1691);
    vec4 _sampled_1 = textureGrad(color_map, spot, _1688, _1691);
    float _2678 = item.metal;
    float _2680 = from_spot.z;
    vec3 _2674 = item.tint.xyz * pow(_sampled_1.xyz, vec3(2.2000000476837158203125));
    vec3 _1989 = (textureGrad(normal_map, spot, _1688, _1691).xyz * 2.0) - vec3(1.0);
    vec2 _1991 = _1989.xy * ((scene.bumps * item.bumps) * smoothstep(0.0, 0.3499999940395355224609375, _1682));
    vec3 _2884 = _1989;
    _2884.x = _1991.x;
    _2884.y = _1991.y;
    vec3 _2675 = normalize(((_1655 * _2884.z) + (_1663 * _2884.x)) + (_1668 * _2884.y));
    float _2677 = item.rough * _sampled.y;
    float _920;
    if (scene.relief > 0.0)
    {
        _920 = 0.0;
    }
    else
    {
        _920 = _sampled.z * _2678;
    }
    _2678 = _920;
    float _2009;
    do
    {
        if (scene.occlusion <= 0.0)
        {
            _2009 = 1.0;
            break;
        }
        uvec2 _2021 = uvec2(textureSize(arm_map, 0));
        vec2 _2010;
        vec2 _2887 = _2010;
        _2887.x = float(_2021.x);
        _2887.y = float(_2021.y);
        _2010 = _2887;
        float _2029 = log2(_2887.x / scene.occlusion);
        vec2 _2045 = _1688 * _2887;
        float _2046 = dot(_2045, _2045);
        vec2 _2047 = _1691 * _2887;
        float _2048 = dot(_2047, _2047);
        float _2051 = 0.5 * log2(isnan(_2048) ? _2046 : (isnan(_2046) ? _2048 : max(_2046, _2048)));
        float _2040;
        if (_2029 > (isnan(0.0) ? _2051 : (isnan(_2051) ? 0.0 : max(_2051, 0.0))))
        {
            _2040 = textureLod(arm_map, spot, _2029).x;
        }
        else
        {
            _2040 = _sampled.x;
        }
        _2009 = _2040;
        break;
    } while(false);
    float _978 = _2680;
    float _979 = _978 * mix(1.0, _sampled_1.w, item.clear);
    _2680 = _979;
    vec3 _985 = _2674 * scene.paler;
    vec3 _2063 = _2674 * scene.paler;
    vec3 _2064 = mix(mix(min(_2063, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_2063)), _2063, isnan(vec3(0.89999997615814208984375)));
    float _2074 = clamp(_2677, 0.0500000007450580596923828125, 1.0);
    vec3 _2139 = normalize(scene.to_sun.xyz + _1676);
    float _2142 = dot(_2675, scene.to_sun.xyz);
    float _2143 = isnan(0.0) ? _2142 : (isnan(_2142) ? 0.0 : max(_2142, 0.0));
    float _2144 = dot(_2675, _1676);
    float _2145 = isnan(0.001000000047497451305389404296875) ? _2144 : (isnan(_2144) ? 0.001000000047497451305389404296875 : max(_2144, 0.001000000047497451305389404296875));
    float _2148 = _2074 * _2074;
    vec3 _2164 = mix(vec3(0.039999999105930328369140625), _2064, vec3(_2678));
    vec4 _2211 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _2074) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _2212 = _2211.x;
    float _2213 = _2212 * _2212;
    float _2215 = exp2((-9.27999973297119140625) * _2145);
    float _2219 = ((isnan(_2215) ? _2213 : (isnan(_2213) ? _2215 : min(_2213, _2215))) * _2212) + _2211.y;
    vec3 _2228 = (_2164 * (((-1.03999996185302734375) * _2219) + _2211.z)) + vec3((1.03999996185302734375 * _2219) + _2211.w);
    vec3 _2173 = ((_2064 * (1.0 - _2678)) * (vec3(1.0) - _2228)) * _979;
    float _2174 = dot(_2139, _1676);
    float _2177 = dot(_2675, _2139);
    float _2178 = isnan(0.0) ? _2177 : (isnan(_2177) ? 0.0 : max(_2177, 0.0));
    float _2239 = _2148 * _2148;
    float _2243 = ((_2178 * _2178) * (_2239 - 1.0)) + 1.0;
    float _2249 = _2148 * _2148;
    float _2251 = 1.0 - _2249;
    float _2261 = (_2143 * sqrt(((_2145 * _2145) * _2251) + _2249)) + (_2145 * sqrt(((_2143 * _2143) * _2251) + _2249));
    vec3 _2191 = normalize(mix(reflect(-_1676, _2675), _2675, vec3(_2148 * _2148)));
    vec3 _2320 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _2675.y)) + (scene.wall.data[2u].xyz * _2675.z)) + (scene.wall.data[3u].xyz * _2675.x)) + (scene.wall.data[4u].xyz * (_2675.x * _2675.y))) + (scene.wall.data[5u].xyz * (_2675.y * _2675.z))) + (scene.wall.data[6u].xyz * (((3.0 * _2675.z) * _2675.z) - 1.0))) + (scene.wall.data[7u].xyz * (_2675.x * _2675.z))) + (scene.wall.data[8u].xyz * ((_2675.x * _2675.x) - (_2675.y * _2675.y)));
    vec4 _2199 = textureLod(place_map, vec2(0.5 + (atan(_2191.x, -_2191.z) * 0.079577468335628509521484375), acos(clamp(_2191.y, -1.0, 1.0)) * 0.3183098733425140380859375), _2074 * 5.0);
    vec3 _2340 = _2199.xyz * _2199.w;
    vec3 _2345 = -((((_2173 + ((_2164 + ((vec3(1.0) - _2164) * pow(1.0 - (isnan(0.0) ? _2174 : (isnan(_2174) ? 0.0 : max(_2174, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_2239 / ((3.1415927410125732421875 * _2243) * _2243))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _2261 : (isnan(_2261) ? 9.9999997473787516355514526367188e-05 : max(_2261, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _2143) * clamp(dot(_1655, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * (sun_1 * _1853))) + (((_2173 * mix(mix(max(_2320, vec3(0.0)), vec3(0.0), isnan(_2320)), _2320, isnan(vec3(0.0)))) + (_2228 * ((_2340 * _2340) * 16.0))) * _2009)) + (mix(mix(min(_985, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_985)), _985, isnan(vec3(0.89999997615814208984375))) * item.glow));
    entryPointParam_skinFragment = vec4(pow(vec3(1.0) - exp(_2345), vec3(0.454545438289642333984375)), _979) * scene.to_sun.w;
}

)gles";
        if (entry == "sunVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg push Item_std430 23 128
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member middle_x 104 4
// vkg member middle_y 108 4
// vkg member middle_z 112 4
// vkg member half_x 116 4
// vkg member half_y 120 4
// vkg member half_z 124 4
#version 310 es

struct _Array_std430_vector_float_4_3
{
    vec4 data[3];
};

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

layout(binding = 3, std140) uniform Scene_std140
{
    layout(row_major) mat4 clip_from_world;
    layout(row_major) mat4 world_from_model;
    layout(row_major) mat4 sun_from_world;
    vec4 eye;
    vec4 to_sun;
    vec4 sunlight;
    _Array_std140_vector_float_4_9 wall;
    float reach;
    float paler;
    float relief;
    float rows;
    float shadows;
    float occlusion;
    float bumps;
    float unused;
} scene;

layout(binding = 23, std140) uniform Item_std430
{
    _Array_std430_vector_float_4_3 place;
    vec4 tint;
    vec4 laid;
    float reach;
    float rough;
    float metal;
    float glow;
    float clear;
    float bumps;
    float middle_x;
    float middle_y;
    float middle_z;
    float half_x;
    float half_y;
    float half_z;
} item;

layout(location = 0) in vec4 corner_at;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _2359 = vec4(corner_at.xyz * item.reach, 1.0);
    vec4 _1417 = vec4(vec3(dot(item.place.data[0], _2359), dot(item.place.data[1], _2359), dot(item.place.data[2], _2359)), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1417.x, -_1417.y, _1417.z, 1.0);
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    gl_Position.y = -gl_Position.y;
}

)gles";
        if (entry == "sunFragment") return R"gles(// vkg 1
// vkg stage fragment
#version 310 es
precision highp float;
precision highp int;

struct _Array_std430_vector_float_4_3
{
    vec4 data[3];
};

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

void main()
{
}

)gles";
        return {};
    }
}
