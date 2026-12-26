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
    float bumps;
    float unused;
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
    vec3 _1221 = (vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz;
    vec4 _106 = vec4(_1221, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1228 = _106.w;
    gl_Position = vec4(_106.x, -_106.y, 0.5 * (_106.z + _1228), _1228);
    entryPointParam_skinVertex_place = _1221;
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
    float bumps;
    float unused;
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
    vec2 _1234 = dFdx(from_spot.xy);
    vec2 _1237 = dFdy(from_spot.xy);
    vec2 spot;
    float sun_1;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _2119 = size;
        _2119.x = float(_vecSize.x);
        _2119.y = float(_vecSize.y);
        size = _2119;
        float _270 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _216);
        vec2 _1240 = _1234 * _2119;
        float _1241 = dot(_1240, _1240);
        vec2 _1242 = _1237 * _2119;
        float _1243 = dot(_1242, _1242);
        float _1246 = 0.5 * log2(isnan(_1243) ? _1241 : (isnan(_1241) ? _1243 : max(_1241, _1243)));
        float _1247 = isnan(0.0) ? _1246 : (isnan(_1246) ? 0.0 : max(_1246, 0.0));
        int _1259 = int(mix(28.0, 10.0, _216));
        float _1261 = 1.0 / float(_1259);
        vec2 _1272 = ((vec2(-dot(_212, _199), dot(_212, v)) / vec2(isnan(0.20000000298023223876953125) ? _216 : (isnan(_216) ? 0.20000000298023223876953125 : max(_216, 0.20000000298023223876953125)))) * _270) * _1261;
        vec4 _1279 = textureLod(arm_map, fract(from_spot.xy), _1247);
        float _1281 = _1279.z;
        float _1284;
        float _1285;
        float _1287;
        vec2 _1288;
        _1284 = _1281;
        _1285 = 1.0 - _1281;
        _1287 = 1.0;
        _1288 = from_spot.xy;
        float _1300;
        vec2 _1301;
        float _1302;
        float _1307;
        int _1310;
        int _1286 = 0;
        for (;;)
        {
            bool _1297;
            if (_1286 < _1259)
            {
                _1297 = _1287 > _1284;
            }
            else
            {
                _1297 = false;
            }
            if (!_1297)
            {
                break;
            }
            _1300 = _1287 - _1284;
            _1301 = _1288 + _1272;
            _1302 = _1287 - _1261;
            _1307 = textureLod(arm_map, fract(_1301), _1247).z;
            _1310 = _1286 + 1;
            _1284 = _1307;
            _1285 = _1300;
            _1286 = _1310;
            _1287 = _1302;
            _1288 = _1301;
            continue;
        }
        float _1313 = _1284 - _1287;
        float _1314 = _1313 + _1285;
        vec2 _1319 = _1288 - (_1272 * clamp(_1313 / (isnan(9.9999997473787516355514526367188e-05) ? _1314 : (isnan(_1314) ? 9.9999997473787516355514526367188e-05 : max(_1314, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float sun;
        if (shaded)
        {
            vec4 _1326 = textureLod(arm_map, fract(_1319), _1247);
            float _1328 = _1326.z;
            vec2 _1339 = (vec2(dot(scene.to_sun.xyz, _199), -dot(scene.to_sun.xyz, v)) / vec2(isnan(0.1500000059604644775390625) ? _217 : (isnan(_217) ? 0.1500000059604644775390625 : max(_217, 0.1500000059604644775390625)))) * _270;
            float _1341;
            _1341 = 0.0;
            float _1362;
            int _1365;
            int _1342 = 1;
            for (;;)
            {
                if (!(_1342 <= 10))
                {
                    break;
                }
                float _1352 = ((1.0 - _1328) * float(_1342)) * 0.100000001490116119384765625;
                float _1361 = (textureLod(arm_map, fract(_1319 + (_1339 * _1352)), _1247).z - _1328) - _1352;
                _1362 = isnan(_1361) ? _1341 : (isnan(_1341) ? _1361 : max(_1341, _1361));
                _1365 = _1342 + 1;
                _1341 = _1362;
                _1342 = _1365;
                continue;
            }
            sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1341);
        }
        else
        {
            sun = 1.0;
        }
        spot = fract(_1319);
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
        uvec2 _1377 = uvec2(textureSize(sun_map, 0));
        vec2 _1370;
        vec2 _2123 = _1370;
        _2123.x = float(_1377.x);
        _2123.y = float(_1377.y);
        _1370 = _2123;
        vec4 _1398 = vec4(from_place + ((even * (2.0 / (_2123.x * length(spvWorkaroundRowMajor(scene.sun_from_world)[0].xyz)))) * (1.39999997615814208984375 + (3.2999999523162841796875 * (1.0 - clamp(dot(even, scene.to_sun.xyz), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        vec2 _1408 = ((vec2(0.5) + ((_1398.xy * 0.5) * vec2(1.0, scene.rows))) * _2123) - vec2(0.5);
        vec2 _1409 = floor(_1408);
        vec2 _1410 = _1408 - _1409;
        float _1413;
        _1413 = 0.0;
        int _1482;
        float _1422;
        int _1412 = -1;
        for (;;)
        {
            if (!(_1412 <= 2))
            {
                break;
            }
            _1422 = _1413;
            float _1474;
            int _1477;
            int _1421 = -1;
            for (;;)
            {
                if (!(_1421 <= 2))
                {
                    break;
                }
                float _1449;
                if (_1421 == (-1))
                {
                    _1449 = 1.0 - _1410.x;
                }
                else
                {
                    float _1444;
                    if (_1421 == 2)
                    {
                        _1444 = _1410.x;
                    }
                    else
                    {
                        _1444 = 1.0;
                    }
                    _1449 = _1444;
                }
                float _1462;
                if (_1412 == (-1))
                {
                    _1462 = 1.0 - _1410.y;
                }
                else
                {
                    float _1457;
                    if (_1412 == 2)
                    {
                        _1457 = _1410.y;
                    }
                    else
                    {
                        _1457 = 1.0;
                    }
                    _1462 = _1457;
                }
                _1474 = _1422 + ((_1449 * _1462) * step(_1398.z, dot(texelFetch(sun_map, ivec3(clamp(ivec2(_1409) + ivec2(_1421, _1412), ivec2(0), ivec2(_1370) - ivec2(1)), 0).xy, 0).xyz, vec3(1.0, 0.0039215688593685626983642578125, 1.5378700481960549950599670410156e-05))));
                _1477 = _1421 + 1;
                _1421 = _1477;
                _1422 = _1474;
                continue;
            }
            _1482 = _1412 + 1;
            _1412 = _1482;
            _1413 = _1422;
            continue;
        }
        sun_2 = sun_1 * (_1413 * 0.111111111938953399658203125);
    }
    else
    {
        sun_2 = sun_1;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1234, _1237);
    vec3 _660 = pow(textureGrad(color_map, spot, _1234, _1237).xyz, vec3(2.2000000476837158203125)) * scene.paler;
    vec3 _1925 = mix(mix(min(_660, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_660)), _660, isnan(vec3(0.89999997615814208984375)));
    vec3 _1927 = even;
    vec3 _1495 = (textureGrad(normal_map, spot, _1234, _1237).xyz * 2.0) - vec3(1.0);
    vec2 _1497 = _1495.xy * (scene.bumps * smoothstep(0.0, 0.3499999940395355224609375, _216));
    vec3 _2128 = _1495;
    _2128.x = _1497.x;
    _2128.y = _1497.y;
    vec3 _1926 = normalize(((even * _2128.z) + (_199 * _2128.x)) + (v * _2128.y));
    float _1928 = clamp(_sampled.y, 0.0500000007450580596923828125, 1.0);
    float _725;
    if (scene.relief > 0.0)
    {
        _725 = 0.0;
    }
    else
    {
        _725 = _sampled.z;
    }
    float _1929 = _725;
    float _1515;
    do
    {
        if (scene.occlusion <= 0.0)
        {
            _1515 = 1.0;
            break;
        }
        uvec2 _1527 = uvec2(textureSize(arm_map, 0));
        vec2 _1516;
        vec2 _2131 = _1516;
        _2131.x = float(_1527.x);
        _2131.y = float(_1527.y);
        _1516 = _2131;
        float _1535 = log2(_2131.x / scene.occlusion);
        vec2 _1551 = _1234 * _2131;
        float _1552 = dot(_1551, _1551);
        vec2 _1553 = _1237 * _2131;
        float _1554 = dot(_1553, _1553);
        float _1557 = 0.5 * log2(isnan(_1554) ? _1552 : (isnan(_1552) ? _1554 : max(_1552, _1554)));
        float _1546;
        if (_1535 > (isnan(0.0) ? _1557 : (isnan(_1557) ? 0.0 : max(_1557, 0.0))))
        {
            _1546 = textureLod(arm_map, spot, _1535).x;
        }
        else
        {
            _1546 = _sampled.x;
        }
        _1515 = _1546;
        break;
    } while(false);
    vec3 _1596 = normalize(scene.to_sun.xyz + _212);
    float _1599 = dot(_1926, scene.to_sun.xyz);
    float _1600 = isnan(0.0) ? _1599 : (isnan(_1599) ? 0.0 : max(_1599, 0.0));
    float _1601 = dot(_1926, _212);
    float _1602 = isnan(0.001000000047497451305389404296875) ? _1601 : (isnan(_1601) ? 0.001000000047497451305389404296875 : max(_1601, 0.001000000047497451305389404296875));
    float _1605 = _1928 * _1928;
    vec3 _1621 = mix(vec3(0.039999999105930328369140625), _1925, vec3(_1929));
    vec4 _1668 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _1928) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _1669 = _1668.x;
    float _1670 = _1669 * _1669;
    float _1672 = exp2((-9.27999973297119140625) * _1602);
    float _1676 = ((isnan(_1672) ? _1670 : (isnan(_1670) ? _1672 : min(_1670, _1672))) * _1669) + _1668.y;
    vec3 _1685 = (_1621 * (((-1.03999996185302734375) * _1676) + _1668.z)) + vec3((1.03999996185302734375 * _1676) + _1668.w);
    vec3 _1630 = ((_1925 * (1.0 - _1929)) * (vec3(1.0) - _1685)) * from_spot.z;
    float _1631 = dot(_1596, _212);
    float _1634 = dot(_1926, _1596);
    float _1635 = isnan(0.0) ? _1634 : (isnan(_1634) ? 0.0 : max(_1634, 0.0));
    float _1696 = _1605 * _1605;
    float _1700 = ((_1635 * _1635) * (_1696 - 1.0)) + 1.0;
    float _1706 = _1605 * _1605;
    float _1708 = 1.0 - _1706;
    float _1718 = (_1600 * sqrt(((_1602 * _1602) * _1708) + _1706)) + (_1602 * sqrt(((_1600 * _1600) * _1708) + _1706));
    vec3 _1648 = normalize(mix(reflect(-_212, _1926), _1926, vec3(_1605 * _1605)));
    vec3 _1777 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _1926.y)) + (scene.wall.data[2u].xyz * _1926.z)) + (scene.wall.data[3u].xyz * _1926.x)) + (scene.wall.data[4u].xyz * (_1926.x * _1926.y))) + (scene.wall.data[5u].xyz * (_1926.y * _1926.z))) + (scene.wall.data[6u].xyz * (((3.0 * _1926.z) * _1926.z) - 1.0))) + (scene.wall.data[7u].xyz * (_1926.x * _1926.z))) + (scene.wall.data[8u].xyz * ((_1926.x * _1926.x) - (_1926.y * _1926.y)));
    vec4 _1656 = textureLod(place_map, vec2(0.5 + (atan(_1648.x, -_1648.z) * 0.079577468335628509521484375), acos(clamp(_1648.y, -1.0, 1.0)) * 0.3183098733425140380859375), _1928 * 5.0);
    vec3 _1797 = _1656.xyz * _1656.w;
    vec4 _1117 = vec4(pow(vec3(1.0) - exp(-(((_1630 + ((_1621 + ((vec3(1.0) - _1621) * pow(1.0 - (isnan(0.0) ? _1631 : (isnan(_1631) ? 0.0 : max(_1631, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_1696 / ((3.1415927410125732421875 * _1700) * _1700))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _1718 : (isnan(_1718) ? 9.9999997473787516355514526367188e-05 : max(_1718, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _1600) * clamp(dot(_1927, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * sun_2)) + (((_1630 * mix(mix(max(_1777, vec3(0.0)), vec3(0.0), isnan(_1777)), _1777, isnan(vec3(0.0)))) + (_1685 * ((_1797 * _1797) * 16.0))) * _1515))), vec3(0.454545438289642333984375)), from_spot.z) * scene.to_sun.w;
    entryPointParam_skinFragment = _1117;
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
    float bumps;
    float unused;
} scene;

layout(location = 0) in vec4 corner_at;
layout(location = 0) out float entryPointParam_sunVertex_far;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1141 = vec4((vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz, 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1141.x, -_1141.y, _1141.z, 1.0);
    entryPointParam_sunVertex_far = _1141.z;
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
    vec3 _1834 = fract(vec3(1.0, 255.0, 65025.0) * (clamp(from_far, 0.0, 1.0) * 0.999989986419677734375));
    vec2 _1839 = _1834.xy - (_1834.yz * vec2(0.0039215688593685626983642578125));
    vec3 _2136 = _1834;
    _2136.x = _1839.x;
    _2136.y = _1839.y;
    entryPointParam_sunFragment = vec4(_2136, 1.0);
}

)gles";
        return {};
    }
}
