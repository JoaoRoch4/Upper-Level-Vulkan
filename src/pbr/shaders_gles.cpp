// Written by python build.py --pbr from shaders/pbr/*.slang: change those.
#include <pbr/pbr.hpp>

namespace pbr::detail
{
    auto gles_text(std::string_view entry) -> std::string_view
    {
        if (entry == "skinVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
#version 310 es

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
    vec2 unused;
} scene;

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
    vec3 _1217 = (vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz;
    vec4 _106 = vec4(_1217, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1224 = _106.w;
    gl_Position = vec4(_106.x, -_106.y, 0.5 * (_106.z + _1224), _1224);
    entryPointParam_skinVertex_place = _1217;
    entryPointParam_skinVertex_facing = corner_normal.xyz * mat3(spvWorkaroundRowMajor(scene.world_from_model)[0].xyz, spvWorkaroundRowMajor(scene.world_from_model)[1].xyz, spvWorkaroundRowMajor(scene.world_from_model)[2].xyz);
    entryPointParam_skinVertex_along = vec4(corner_tangent.xyz * mat3(spvWorkaroundRowMajor(scene.world_from_model)[0].xyz, spvWorkaroundRowMajor(scene.world_from_model)[1].xyz, spvWorkaroundRowMajor(scene.world_from_model)[2].xyz), corner_tangent.w);
    entryPointParam_skinVertex_spot = vec3(corner_uv, corner_at.w);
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
#version 310 es
precision highp float;
precision highp int;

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
    vec2 unused;
} scene;

layout(binding = 2) uniform highp sampler2D arm_map;
layout(binding = 5) uniform highp sampler2D sun_map;
layout(binding = 0) uniform highp sampler2D color_map;
layout(binding = 1) uniform highp sampler2D normal_map;
layout(binding = 4) uniform highp sampler2D place_map;

layout(location = 1) in vec3 from_facing;
layout(location = 2) in vec4 from_along;
layout(location = 0) in vec3 from_place;
layout(location = 3) in vec3 from_spot;
layout(location = 0) out vec4 entryPointParam_skinFragment;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    float side;
    if (gl_FrontFacing)
    {
        side = 1.0;
    }
    else
    {
        side = -1.0;
    }
    vec3 even = normalize(from_facing) * side;
    vec3 _199 = normalize(from_along.xyz - (even * dot(from_along.xyz, even)));
    vec3 v = cross(even, _199) * (from_along.w * side);
    vec3 _212 = normalize(scene.eye.xyz - from_place);
    float _216 = dot(even, _212);
    float _217 = dot(even, scene.to_sun.xyz);
    bool shaded;
    if (scene.shadows > 0.0)
    {
        shaded = _217 > 0.0;
    }
    else
    {
        shaded = false;
    }
    vec2 _1230 = dFdx(from_spot.xy);
    vec2 _1233 = dFdy(from_spot.xy);
    vec2 spot;
    float sun_1;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _2115 = size;
        _2115.x = float(_vecSize.x);
        _2115.y = float(_vecSize.y);
        size = _2115;
        float _270 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _216);
        vec2 _1236 = _1230 * _2115;
        float _1237 = dot(_1236, _1236);
        vec2 _1238 = _1233 * _2115;
        float _1239 = dot(_1238, _1238);
        float _1242 = 0.5 * log2(isnan(_1239) ? _1237 : (isnan(_1237) ? _1239 : max(_1237, _1239)));
        float _1243 = isnan(0.0) ? _1242 : (isnan(_1242) ? 0.0 : max(_1242, 0.0));
        int _1255 = int(mix(28.0, 10.0, _216));
        float _1257 = 1.0 / float(_1255);
        vec2 _1268 = ((vec2(-dot(_212, _199), dot(_212, v)) / vec2(isnan(0.20000000298023223876953125) ? _216 : (isnan(_216) ? 0.20000000298023223876953125 : max(_216, 0.20000000298023223876953125)))) * _270) * _1257;
        vec4 _1275 = textureLod(arm_map, fract(from_spot.xy), _1243);
        float _1277 = _1275.z;
        float _1280;
        float _1281;
        float _1283;
        vec2 _1284;
        _1280 = _1277;
        _1281 = 1.0 - _1277;
        _1283 = 1.0;
        _1284 = from_spot.xy;
        float _1296;
        vec2 _1297;
        float _1298;
        float _1303;
        int _1306;
        int _1282 = 0;
        for (;;)
        {
            bool _1293;
            if (_1282 < _1255)
            {
                _1293 = _1283 > _1280;
            }
            else
            {
                _1293 = false;
            }
            if (!_1293)
            {
                break;
            }
            _1296 = _1283 - _1280;
            _1297 = _1284 + _1268;
            _1298 = _1283 - _1257;
            _1303 = textureLod(arm_map, fract(_1297), _1243).z;
            _1306 = _1282 + 1;
            _1280 = _1303;
            _1281 = _1296;
            _1282 = _1306;
            _1283 = _1298;
            _1284 = _1297;
            continue;
        }
        float _1309 = _1280 - _1283;
        float _1310 = _1309 + _1281;
        vec2 _1315 = _1284 - (_1268 * clamp(_1309 / (isnan(9.9999997473787516355514526367188e-05) ? _1310 : (isnan(_1310) ? 9.9999997473787516355514526367188e-05 : max(_1310, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float sun;
        if (shaded)
        {
            vec4 _1322 = textureLod(arm_map, fract(_1315), _1243);
            float _1324 = _1322.z;
            vec2 _1335 = (vec2(dot(scene.to_sun.xyz, _199), -dot(scene.to_sun.xyz, v)) / vec2(isnan(0.1500000059604644775390625) ? _217 : (isnan(_217) ? 0.1500000059604644775390625 : max(_217, 0.1500000059604644775390625)))) * _270;
            float _1337;
            _1337 = 0.0;
            float _1358;
            int _1361;
            int _1338 = 1;
            for (;;)
            {
                if (!(_1338 <= 10))
                {
                    break;
                }
                float _1348 = ((1.0 - _1324) * float(_1338)) * 0.100000001490116119384765625;
                float _1357 = (textureLod(arm_map, fract(_1315 + (_1335 * _1348)), _1243).z - _1324) - _1348;
                _1358 = isnan(_1357) ? _1337 : (isnan(_1337) ? _1357 : max(_1337, _1357));
                _1361 = _1338 + 1;
                _1337 = _1358;
                _1338 = _1361;
                continue;
            }
            sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1337);
        }
        else
        {
            sun = 1.0;
        }
        spot = fract(_1315);
        sun_1 = sun;
    }
    else
    {
        spot = from_spot.xy;
        sun_1 = 1.0;
    }
    float sun_2;
    if (shaded)
    {
        uvec2 _1373 = uvec2(textureSize(sun_map, 0));
        vec2 _1366;
        vec2 _2119 = _1366;
        _2119.x = float(_1373.x);
        _2119.y = float(_1373.y);
        _1366 = _2119;
        vec4 _1394 = vec4(from_place + ((even * (2.0 / (_2119.x * length(spvWorkaroundRowMajor(scene.sun_from_world)[0].xyz)))) * (1.39999997615814208984375 + (3.2999999523162841796875 * (1.0 - clamp(dot(even, scene.to_sun.xyz), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        vec2 _1404 = ((vec2(0.5) + ((_1394.xy * 0.5) * vec2(1.0, scene.rows))) * _2119) - vec2(0.5);
        vec2 _1405 = floor(_1404);
        vec2 _1406 = _1404 - _1405;
        float _1409;
        _1409 = 0.0;
        int _1478;
        float _1418;
        int _1408 = -1;
        for (;;)
        {
            if (!(_1408 <= 2))
            {
                break;
            }
            _1418 = _1409;
            float _1470;
            int _1473;
            int _1417 = -1;
            for (;;)
            {
                if (!(_1417 <= 2))
                {
                    break;
                }
                float _1445;
                if (_1417 == (-1))
                {
                    _1445 = 1.0 - _1406.x;
                }
                else
                {
                    float _1440;
                    if (_1417 == 2)
                    {
                        _1440 = _1406.x;
                    }
                    else
                    {
                        _1440 = 1.0;
                    }
                    _1445 = _1440;
                }
                float _1458;
                if (_1408 == (-1))
                {
                    _1458 = 1.0 - _1406.y;
                }
                else
                {
                    float _1453;
                    if (_1408 == 2)
                    {
                        _1453 = _1406.y;
                    }
                    else
                    {
                        _1453 = 1.0;
                    }
                    _1458 = _1453;
                }
                _1470 = _1418 + ((_1445 * _1458) * step(_1394.z, dot(texelFetch(sun_map, ivec3(clamp(ivec2(_1405) + ivec2(_1417, _1408), ivec2(0), ivec2(_1366) - ivec2(1)), 0).xy, 0).xyz, vec3(1.0, 0.0039215688593685626983642578125, 1.5378700481960549950599670410156e-05))));
                _1473 = _1417 + 1;
                _1417 = _1473;
                _1418 = _1470;
                continue;
            }
            _1478 = _1408 + 1;
            _1408 = _1478;
            _1409 = _1418;
            continue;
        }
        sun_2 = sun_1 * (_1409 * 0.111111111938953399658203125);
    }
    else
    {
        sun_2 = sun_1;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1230, _1233);
    vec3 _660 = pow(textureGrad(color_map, spot, _1230, _1233).xyz, vec3(2.2000000476837158203125)) * scene.paler;
    vec3 _1921 = mix(mix(min(_660, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_660)), _660, isnan(vec3(0.89999997615814208984375)));
    vec3 _1923 = even;
    vec3 _1491 = (textureGrad(normal_map, spot, _1230, _1233).xyz * 2.0) - vec3(1.0);
    vec2 _1493 = _1491.xy * smoothstep(0.0, 0.3499999940395355224609375, _216);
    vec3 _2124 = _1491;
    _2124.x = _1493.x;
    _2124.y = _1493.y;
    vec3 _1922 = normalize(((even * _2124.z) + (_199 * _2124.x)) + (v * _2124.y));
    float _1924 = clamp(_sampled.y, 0.0500000007450580596923828125, 1.0);
    float _721;
    if (scene.relief > 0.0)
    {
        _721 = 0.0;
    }
    else
    {
        _721 = _sampled.z;
    }
    float _1925 = _721;
    float _1511;
    do
    {
        if (scene.occlusion <= 0.0)
        {
            _1511 = 1.0;
            break;
        }
        uvec2 _1523 = uvec2(textureSize(arm_map, 0));
        vec2 _1512;
        vec2 _2127 = _1512;
        _2127.x = float(_1523.x);
        _2127.y = float(_1523.y);
        _1512 = _2127;
        float _1531 = log2(_2127.x / scene.occlusion);
        vec2 _1547 = _1230 * _2127;
        float _1548 = dot(_1547, _1547);
        vec2 _1549 = _1233 * _2127;
        float _1550 = dot(_1549, _1549);
        float _1553 = 0.5 * log2(isnan(_1550) ? _1548 : (isnan(_1548) ? _1550 : max(_1548, _1550)));
        float _1542;
        if (_1531 > (isnan(0.0) ? _1553 : (isnan(_1553) ? 0.0 : max(_1553, 0.0))))
        {
            _1542 = textureLod(arm_map, spot, _1531).x;
        }
        else
        {
            _1542 = _sampled.x;
        }
        _1511 = _1542;
        break;
    } while(false);
    vec3 _1592 = normalize(scene.to_sun.xyz + _212);
    float _1595 = dot(_1922, scene.to_sun.xyz);
    float _1596 = isnan(0.0) ? _1595 : (isnan(_1595) ? 0.0 : max(_1595, 0.0));
    float _1597 = dot(_1922, _212);
    float _1598 = isnan(0.001000000047497451305389404296875) ? _1597 : (isnan(_1597) ? 0.001000000047497451305389404296875 : max(_1597, 0.001000000047497451305389404296875));
    float _1601 = _1924 * _1924;
    vec3 _1617 = mix(vec3(0.039999999105930328369140625), _1921, vec3(_1925));
    vec4 _1664 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _1924) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _1665 = _1664.x;
    float _1666 = _1665 * _1665;
    float _1668 = exp2((-9.27999973297119140625) * _1598);
    float _1672 = ((isnan(_1668) ? _1666 : (isnan(_1666) ? _1668 : min(_1666, _1668))) * _1665) + _1664.y;
    vec3 _1681 = (_1617 * (((-1.03999996185302734375) * _1672) + _1664.z)) + vec3((1.03999996185302734375 * _1672) + _1664.w);
    vec3 _1626 = ((_1921 * (1.0 - _1925)) * (vec3(1.0) - _1681)) * from_spot.z;
    float _1627 = dot(_1592, _212);
    float _1630 = dot(_1922, _1592);
    float _1631 = isnan(0.0) ? _1630 : (isnan(_1630) ? 0.0 : max(_1630, 0.0));
    float _1692 = _1601 * _1601;
    float _1696 = ((_1631 * _1631) * (_1692 - 1.0)) + 1.0;
    float _1702 = _1601 * _1601;
    float _1704 = 1.0 - _1702;
    float _1714 = (_1596 * sqrt(((_1598 * _1598) * _1704) + _1702)) + (_1598 * sqrt(((_1596 * _1596) * _1704) + _1702));
    vec3 _1644 = normalize(mix(reflect(-_212, _1922), _1922, vec3(_1601 * _1601)));
    vec3 _1773 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _1922.y)) + (scene.wall.data[2u].xyz * _1922.z)) + (scene.wall.data[3u].xyz * _1922.x)) + (scene.wall.data[4u].xyz * (_1922.x * _1922.y))) + (scene.wall.data[5u].xyz * (_1922.y * _1922.z))) + (scene.wall.data[6u].xyz * (((3.0 * _1922.z) * _1922.z) - 1.0))) + (scene.wall.data[7u].xyz * (_1922.x * _1922.z))) + (scene.wall.data[8u].xyz * ((_1922.x * _1922.x) - (_1922.y * _1922.y)));
    vec4 _1652 = textureLod(place_map, vec2(0.5 + (atan(_1644.x, -_1644.z) * 0.079577468335628509521484375), acos(clamp(_1644.y, -1.0, 1.0)) * 0.3183098733425140380859375), _1924 * 5.0);
    vec3 _1793 = _1652.xyz * _1652.w;
    vec4 _1113 = vec4(pow(vec3(1.0) - exp(-(((_1626 + ((_1617 + ((vec3(1.0) - _1617) * pow(1.0 - (isnan(0.0) ? _1627 : (isnan(_1627) ? 0.0 : max(_1627, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_1692 / ((3.1415927410125732421875 * _1696) * _1696))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _1714 : (isnan(_1714) ? 9.9999997473787516355514526367188e-05 : max(_1714, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _1596) * clamp(dot(_1923, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * sun_2)) + (((_1626 * mix(mix(max(_1773, vec3(0.0)), vec3(0.0), isnan(_1773)), _1773, isnan(vec3(0.0)))) + (_1681 * ((_1793 * _1793) * 16.0))) * _1511))), vec3(0.454545438289642333984375)), from_spot.z) * scene.to_sun.w;
    entryPointParam_skinFragment = _1113;
}

)gles";
        if (entry == "sunVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
#version 310 es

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
    vec2 unused;
} scene;

layout(location = 0) in vec4 corner_at;
layout(location = 0) out float entryPointParam_sunVertex_far;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1137 = vec4((vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz, 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1137.x, -_1137.y, _1137.z, 1.0);
    entryPointParam_sunVertex_far = _1137.z;
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    gl_Position.y = -gl_Position.y;
}

)gles";
        if (entry == "sunFragment") return R"gles(// vkg 1
// vkg stage fragment
#version 310 es
precision highp float;
precision highp int;

struct _Array_std140_vector_float_4_9
{
    vec4 data[9];
};

layout(location = 0) in float from_far;
layout(location = 0) out vec4 entryPointParam_sunFragment;

void main()
{
    vec3 _1830 = fract(vec3(1.0, 255.0, 65025.0) * (clamp(from_far, 0.0, 1.0) * 0.999989986419677734375));
    vec2 _1835 = _1830.xy - (_1830.yz * vec2(0.0039215688593685626983642578125));
    vec3 _2132 = _1830;
    _2132.x = _1835.x;
    _2132.y = _1835.y;
    entryPointParam_sunFragment = vec4(_2132, 1.0);
}

)gles";
        return {};
    }
}
