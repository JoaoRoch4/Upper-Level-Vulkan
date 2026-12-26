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
    vec3 _1116 = (vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz;
    vec4 _106 = vec4(_1116, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1123 = _106.w;
    gl_Position = vec4(_106.x, -_106.y, 0.5 * (_106.z + _1123), _1123);
    entryPointParam_skinVertex_place = _1116;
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
layout(binding = 5) uniform highp sampler2DShadow sun_map;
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
    vec2 _1129 = dFdx(from_spot.xy);
    vec2 _1132 = dFdy(from_spot.xy);
    vec2 spot;
    float sun_1;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _1960 = size;
        _1960.x = float(_vecSize.x);
        _1960.y = float(_vecSize.y);
        size = _1960;
        float _270 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _216);
        vec2 _1135 = _1129 * _1960;
        float _1136 = dot(_1135, _1135);
        vec2 _1137 = _1132 * _1960;
        float _1138 = dot(_1137, _1137);
        float _1141 = 0.5 * log2(isnan(_1138) ? _1136 : (isnan(_1136) ? _1138 : max(_1136, _1138)));
        float _1142 = isnan(0.0) ? _1141 : (isnan(_1141) ? 0.0 : max(_1141, 0.0));
        int _1154 = int(mix(28.0, 10.0, _216));
        float _1156 = 1.0 / float(_1154);
        vec2 _1167 = ((vec2(-dot(_212, _199), dot(_212, v)) / vec2(isnan(0.20000000298023223876953125) ? _216 : (isnan(_216) ? 0.20000000298023223876953125 : max(_216, 0.20000000298023223876953125)))) * _270) * _1156;
        vec4 _1174 = textureLod(arm_map, fract(from_spot.xy), _1142);
        float _1176 = _1174.z;
        float _1179;
        float _1180;
        float _1182;
        vec2 _1183;
        _1179 = _1176;
        _1180 = 1.0 - _1176;
        _1182 = 1.0;
        _1183 = from_spot.xy;
        float _1195;
        vec2 _1196;
        float _1197;
        float _1202;
        int _1205;
        int _1181 = 0;
        for (;;)
        {
            bool _1192;
            if (_1181 < _1154)
            {
                _1192 = _1182 > _1179;
            }
            else
            {
                _1192 = false;
            }
            if (!_1192)
            {
                break;
            }
            _1195 = _1182 - _1179;
            _1196 = _1183 + _1167;
            _1197 = _1182 - _1156;
            _1202 = textureLod(arm_map, fract(_1196), _1142).z;
            _1205 = _1181 + 1;
            _1179 = _1202;
            _1180 = _1195;
            _1181 = _1205;
            _1182 = _1197;
            _1183 = _1196;
            continue;
        }
        float _1208 = _1179 - _1182;
        float _1209 = _1208 + _1180;
        vec2 _1214 = _1183 - (_1167 * clamp(_1208 / (isnan(9.9999997473787516355514526367188e-05) ? _1209 : (isnan(_1209) ? 9.9999997473787516355514526367188e-05 : max(_1209, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float sun;
        if (shaded)
        {
            vec4 _1221 = textureLod(arm_map, fract(_1214), _1142);
            float _1223 = _1221.z;
            vec2 _1234 = (vec2(dot(scene.to_sun.xyz, _199), -dot(scene.to_sun.xyz, v)) / vec2(isnan(0.1500000059604644775390625) ? _217 : (isnan(_217) ? 0.1500000059604644775390625 : max(_217, 0.1500000059604644775390625)))) * _270;
            float _1236;
            _1236 = 0.0;
            float _1257;
            int _1260;
            int _1237 = 1;
            for (;;)
            {
                if (!(_1237 <= 10))
                {
                    break;
                }
                float _1247 = ((1.0 - _1223) * float(_1237)) * 0.100000001490116119384765625;
                float _1256 = (textureLod(arm_map, fract(_1214 + (_1234 * _1247)), _1142).z - _1223) - _1247;
                _1257 = isnan(_1256) ? _1236 : (isnan(_1236) ? _1256 : max(_1236, _1256));
                _1260 = _1237 + 1;
                _1236 = _1257;
                _1237 = _1260;
                continue;
            }
            sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1236);
        }
        else
        {
            sun = 1.0;
        }
        spot = fract(_1214);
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
        uvec2 _1272 = uvec2(textureSize(sun_map, 0));
        vec2 _1265;
        vec2 _1964 = _1265;
        _1964.x = float(_1272.x);
        _1964.y = float(_1272.y);
        _1265 = _1964;
        vec4 _1293 = vec4(from_place + ((even * (2.0 / (_1964.x * length(spvWorkaroundRowMajor(scene.sun_from_world)[0].xyz)))) * (1.39999997615814208984375 + (3.2999999523162841796875 * (1.0 - clamp(dot(even, scene.to_sun.xyz), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        vec2 _1303 = ((vec2(0.5) + ((_1293.xy * 0.5) * vec2(1.0, scene.rows))) * _1964) - vec2(0.5);
        vec2 _1304 = floor(_1303);
        vec2 _1305 = _1303 - _1304;
        float _1307 = clamp(_1293.z, 0.0, 1.0);
        vec2 _1309 = vec2(2.0) - _1305;
        vec2 _1311 = vec2(1.0) + _1305;
        vec2 _1318 = ((_1304 - vec2(0.5)) + (vec2(1.0) / _1309)) / _1964;
        vec2 _1324 = ((_1304 + vec2(1.5)) + (_1305 / _1311)) / _1964;
        float _1325 = _1309.x;
        float _1326 = _1309.y;
        float _1331 = _1311.x;
        float _1340 = _1311.y;
        sun_2 = sun_1 * ((((((_1325 * _1326) * textureLod(sun_map, vec3(_1318, _1307), 0.0)) + ((_1331 * _1326) * textureLod(sun_map, vec3(vec2(_1324.x, _1318.y), _1307), 0.0))) + ((_1325 * _1340) * textureLod(sun_map, vec3(vec2(_1318.x, _1324.y), _1307), 0.0))) + ((_1331 * _1340) * textureLod(sun_map, vec3(_1324, _1307), 0.0))) * 0.111111111938953399658203125);
    }
    else
    {
        sun_2 = sun_1;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1129, _1132);
    vec3 _602 = pow(textureGrad(color_map, spot, _1129, _1132).xyz, vec3(2.2000000476837158203125)) * scene.paler;
    vec3 _1772 = mix(mix(min(_602, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_602)), _602, isnan(vec3(0.89999997615814208984375)));
    vec3 _1774 = even;
    vec3 _1360 = (textureGrad(normal_map, spot, _1129, _1132).xyz * 2.0) - vec3(1.0);
    vec2 _1362 = _1360.xy * (scene.bumps * smoothstep(0.0, 0.3499999940395355224609375, _216));
    vec3 _1969 = _1360;
    _1969.x = _1362.x;
    _1969.y = _1362.y;
    vec3 _1773 = normalize(((even * _1969.z) + (_199 * _1969.x)) + (v * _1969.y));
    float _1775 = clamp(_sampled.y, 0.0500000007450580596923828125, 1.0);
    float _667;
    if (scene.relief > 0.0)
    {
        _667 = 0.0;
    }
    else
    {
        _667 = _sampled.z;
    }
    float _1776 = _667;
    float _1380;
    do
    {
        if (scene.occlusion <= 0.0)
        {
            _1380 = 1.0;
            break;
        }
        uvec2 _1392 = uvec2(textureSize(arm_map, 0));
        vec2 _1381;
        vec2 _1972 = _1381;
        _1972.x = float(_1392.x);
        _1972.y = float(_1392.y);
        _1381 = _1972;
        float _1400 = log2(_1972.x / scene.occlusion);
        vec2 _1416 = _1129 * _1972;
        float _1417 = dot(_1416, _1416);
        vec2 _1418 = _1132 * _1972;
        float _1419 = dot(_1418, _1418);
        float _1422 = 0.5 * log2(isnan(_1419) ? _1417 : (isnan(_1417) ? _1419 : max(_1417, _1419)));
        float _1411;
        if (_1400 > (isnan(0.0) ? _1422 : (isnan(_1422) ? 0.0 : max(_1422, 0.0))))
        {
            _1411 = textureLod(arm_map, spot, _1400).x;
        }
        else
        {
            _1411 = _sampled.x;
        }
        _1380 = _1411;
        break;
    } while(false);
    vec3 _1461 = normalize(scene.to_sun.xyz + _212);
    float _1464 = dot(_1773, scene.to_sun.xyz);
    float _1465 = isnan(0.0) ? _1464 : (isnan(_1464) ? 0.0 : max(_1464, 0.0));
    float _1466 = dot(_1773, _212);
    float _1467 = isnan(0.001000000047497451305389404296875) ? _1466 : (isnan(_1466) ? 0.001000000047497451305389404296875 : max(_1466, 0.001000000047497451305389404296875));
    float _1470 = _1775 * _1775;
    vec3 _1486 = mix(vec3(0.039999999105930328369140625), _1772, vec3(_1776));
    vec4 _1533 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _1775) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _1534 = _1533.x;
    float _1535 = _1534 * _1534;
    float _1537 = exp2((-9.27999973297119140625) * _1467);
    float _1541 = ((isnan(_1537) ? _1535 : (isnan(_1535) ? _1537 : min(_1535, _1537))) * _1534) + _1533.y;
    vec3 _1550 = (_1486 * (((-1.03999996185302734375) * _1541) + _1533.z)) + vec3((1.03999996185302734375 * _1541) + _1533.w);
    vec3 _1495 = ((_1772 * (1.0 - _1776)) * (vec3(1.0) - _1550)) * from_spot.z;
    float _1496 = dot(_1461, _212);
    float _1499 = dot(_1773, _1461);
    float _1500 = isnan(0.0) ? _1499 : (isnan(_1499) ? 0.0 : max(_1499, 0.0));
    float _1561 = _1470 * _1470;
    float _1565 = ((_1500 * _1500) * (_1561 - 1.0)) + 1.0;
    float _1571 = _1470 * _1470;
    float _1573 = 1.0 - _1571;
    float _1583 = (_1465 * sqrt(((_1467 * _1467) * _1573) + _1571)) + (_1467 * sqrt(((_1465 * _1465) * _1573) + _1571));
    vec3 _1513 = normalize(mix(reflect(-_212, _1773), _1773, vec3(_1470 * _1470)));
    vec3 _1642 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _1773.y)) + (scene.wall.data[2u].xyz * _1773.z)) + (scene.wall.data[3u].xyz * _1773.x)) + (scene.wall.data[4u].xyz * (_1773.x * _1773.y))) + (scene.wall.data[5u].xyz * (_1773.y * _1773.z))) + (scene.wall.data[6u].xyz * (((3.0 * _1773.z) * _1773.z) - 1.0))) + (scene.wall.data[7u].xyz * (_1773.x * _1773.z))) + (scene.wall.data[8u].xyz * ((_1773.x * _1773.x) - (_1773.y * _1773.y)));
    vec4 _1521 = textureLod(place_map, vec2(0.5 + (atan(_1513.x, -_1513.z) * 0.079577468335628509521484375), acos(clamp(_1513.y, -1.0, 1.0)) * 0.3183098733425140380859375), _1775 * 5.0);
    vec3 _1662 = _1521.xyz * _1521.w;
    vec4 _1059 = vec4(pow(vec3(1.0) - exp(-(((_1495 + ((_1486 + ((vec3(1.0) - _1486) * pow(1.0 - (isnan(0.0) ? _1496 : (isnan(_1496) ? 0.0 : max(_1496, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_1561 / ((3.1415927410125732421875 * _1565) * _1565))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _1583 : (isnan(_1583) ? 9.9999997473787516355514526367188e-05 : max(_1583, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _1465) * clamp(dot(_1774, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * sun_2)) + (((_1495 * mix(mix(max(_1642, vec3(0.0)), vec3(0.0), isnan(_1642)), _1642, isnan(vec3(0.0)))) + (_1550 * ((_1662 * _1662) * 16.0))) * _1380))), vec3(0.454545438289642333984375)), from_spot.z) * scene.to_sun.w;
    entryPointParam_skinFragment = _1059;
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

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1080 = vec4((vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz, 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1080.x, -_1080.y, _1080.z, 1.0);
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

void main()
{
}

)gles";
        return {};
    }
}
