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
    vec3 _1137 = (vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz;
    vec4 _106 = vec4(_1137, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1144 = _106.w;
    gl_Position = vec4(_106.x, -_106.y, 0.5 * (_106.z + _1144), _1144);
    entryPointParam_skinVertex_place = _1137;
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
    vec3 _193 = normalize(from_along.xyz - (even * dot(from_along.xyz, even)));
    vec3 v = cross(even, _193) * (from_along.w * side);
    vec3 _206 = normalize(scene.eye.xyz - from_place);
    float _210 = dot(even, _206);
    vec2 _1150 = dFdx(from_spot.xy);
    vec2 _1153 = dFdy(from_spot.xy);
    vec2 spot;
    float sun;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _1983 = size;
        _1983.x = float(_vecSize.x);
        _1983.y = float(_vecSize.y);
        size = _1983;
        float _253 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _210);
        vec2 _1156 = _1150 * _1983;
        float _1157 = dot(_1156, _1156);
        vec2 _1158 = _1153 * _1983;
        float _1159 = dot(_1158, _1158);
        float _1162 = 0.5 * log2(isnan(_1159) ? _1157 : (isnan(_1157) ? _1159 : max(_1157, _1159)));
        float _1163 = isnan(0.0) ? _1162 : (isnan(_1162) ? 0.0 : max(_1162, 0.0));
        int _1175 = int(mix(28.0, 10.0, _210));
        float _1177 = 1.0 / float(_1175);
        vec2 _1188 = ((vec2(-dot(_206, _193), dot(_206, v)) / vec2(isnan(0.20000000298023223876953125) ? _210 : (isnan(_210) ? 0.20000000298023223876953125 : max(_210, 0.20000000298023223876953125)))) * _253) * _1177;
        vec4 _1195 = textureLod(arm_map, fract(from_spot.xy), _1163);
        float _1197 = _1195.z;
        float _1200;
        float _1201;
        float _1203;
        vec2 _1204;
        _1200 = _1197;
        _1201 = 1.0 - _1197;
        _1203 = 1.0;
        _1204 = from_spot.xy;
        float _1216;
        vec2 _1217;
        float _1218;
        float _1223;
        int _1226;
        int _1202 = 0;
        for (;;)
        {
            bool _1213;
            if (_1202 < _1175)
            {
                _1213 = _1203 > _1200;
            }
            else
            {
                _1213 = false;
            }
            if (!_1213)
            {
                break;
            }
            _1216 = _1203 - _1200;
            _1217 = _1204 + _1188;
            _1218 = _1203 - _1177;
            _1223 = textureLod(arm_map, fract(_1217), _1163).z;
            _1226 = _1202 + 1;
            _1200 = _1223;
            _1201 = _1216;
            _1202 = _1226;
            _1203 = _1218;
            _1204 = _1217;
            continue;
        }
        float _1229 = _1200 - _1203;
        float _1230 = _1229 + _1201;
        vec2 _1235 = _1204 - (_1188 * clamp(_1229 / (isnan(9.9999997473787516355514526367188e-05) ? _1230 : (isnan(_1230) ? 9.9999997473787516355514526367188e-05 : max(_1230, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float _376 = dot(scene.to_sun.xyz, even);
        vec4 _1242 = textureLod(arm_map, fract(_1235), _1163);
        float _1244 = _1242.z;
        vec2 _1255 = (vec2(dot(scene.to_sun.xyz, _193), -dot(scene.to_sun.xyz, v)) / vec2(isnan(0.1500000059604644775390625) ? _376 : (isnan(_376) ? 0.1500000059604644775390625 : max(_376, 0.1500000059604644775390625)))) * _253;
        float _1257;
        _1257 = 0.0;
        float _1278;
        int _1281;
        int _1258 = 1;
        for (;;)
        {
            if (!(_1258 <= 10))
            {
                break;
            }
            float _1268 = ((1.0 - _1244) * float(_1258)) * 0.100000001490116119384765625;
            float _1277 = (textureLod(arm_map, fract(_1235 + (_1255 * _1268)), _1163).z - _1244) - _1268;
            _1278 = isnan(_1277) ? _1257 : (isnan(_1257) ? _1277 : max(_1257, _1277));
            _1281 = _1258 + 1;
            _1257 = _1278;
            _1258 = _1281;
            continue;
        }
        spot = fract(_1235);
        sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1257);
    }
    else
    {
        spot = from_spot.xy;
        sun = 1.0;
    }
    float sun_1;
    if (dot(even, scene.to_sun.xyz) > 0.0)
    {
        vec4 _1297 = vec4(from_place + (even * (0.006000000052154064178466796875 + (0.01400000043213367462158203125 * (1.0 - clamp(dot(even, scene.to_sun.xyz), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        uvec2 _1302 = uvec2(textureSize(sun_map, 0));
        vec2 _1286;
        vec2 _1987 = _1286;
        _1987.x = float(_1302.x);
        _1987.y = float(_1302.y);
        _1286 = _1987;
        vec2 _1316 = ((vec2(0.5) + ((_1297.xy * 0.5) * vec2(1.0, scene.rows))) * _1987) - vec2(0.5);
        vec2 _1317 = floor(_1316);
        vec2 _1318 = _1316 - _1317;
        float _1321;
        _1321 = 0.0;
        int _1390;
        float _1330;
        int _1320 = -1;
        for (;;)
        {
            if (!(_1320 <= 2))
            {
                break;
            }
            _1330 = _1321;
            float _1382;
            int _1385;
            int _1329 = -1;
            for (;;)
            {
                if (!(_1329 <= 2))
                {
                    break;
                }
                float _1357;
                if (_1329 == (-1))
                {
                    _1357 = 1.0 - _1318.x;
                }
                else
                {
                    float _1352;
                    if (_1329 == 2)
                    {
                        _1352 = _1318.x;
                    }
                    else
                    {
                        _1352 = 1.0;
                    }
                    _1357 = _1352;
                }
                float _1370;
                if (_1320 == (-1))
                {
                    _1370 = 1.0 - _1318.y;
                }
                else
                {
                    float _1365;
                    if (_1320 == 2)
                    {
                        _1365 = _1318.y;
                    }
                    else
                    {
                        _1365 = 1.0;
                    }
                    _1370 = _1365;
                }
                _1382 = _1330 + ((_1357 * _1370) * step(_1297.z, dot(texelFetch(sun_map, ivec3(clamp(ivec2(_1317) + ivec2(_1329, _1320), ivec2(0), ivec2(_1286) - ivec2(1)), 0).xy, 0).xyz, vec3(1.0, 0.0039215688593685626983642578125, 1.5378700481960549950599670410156e-05))));
                _1385 = _1329 + 1;
                _1329 = _1385;
                _1330 = _1382;
                continue;
            }
            _1390 = _1320 + 1;
            _1320 = _1390;
            _1321 = _1330;
            continue;
        }
        sun_1 = sun * (_1321 * 0.111111111938953399658203125);
    }
    else
    {
        sun_1 = sun;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1150, _1153);
    vec3 _634 = pow(textureGrad(color_map, spot, _1150, _1153).xyz, vec3(2.2000000476837158203125)) * scene.paler;
    vec3 _1788 = mix(mix(min(_634, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_634)), _634, isnan(vec3(0.89999997615814208984375)));
    vec3 _1790 = even;
    vec3 _1403 = (textureGrad(normal_map, spot, _1150, _1153).xyz * 2.0) - vec3(1.0);
    vec2 _1405 = _1403.xy * smoothstep(0.0, 0.3499999940395355224609375, _210);
    vec3 _1992 = _1403;
    _1992.x = _1405.x;
    _1992.y = _1405.y;
    vec3 _1789 = normalize(((even * _1992.z) + (_193 * _1992.x)) + (v * _1992.y));
    float _1791 = clamp(_sampled.y, 0.0500000007450580596923828125, 1.0);
    float _696;
    if (scene.relief > 0.0)
    {
        _696 = 0.0;
    }
    else
    {
        _696 = _sampled.z;
    }
    vec3 _1459 = normalize(scene.to_sun.xyz + _206);
    float _1462 = dot(_1789, scene.to_sun.xyz);
    float _1463 = isnan(0.0) ? _1462 : (isnan(_1462) ? 0.0 : max(_1462, 0.0));
    float _1464 = dot(_1789, _206);
    float _1465 = isnan(0.001000000047497451305389404296875) ? _1464 : (isnan(_1464) ? 0.001000000047497451305389404296875 : max(_1464, 0.001000000047497451305389404296875));
    float _1468 = _1791 * _1791;
    vec3 _1484 = mix(vec3(0.039999999105930328369140625), _1788, vec3(_696));
    vec4 _1531 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _1791) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _1532 = _1531.x;
    float _1533 = _1532 * _1532;
    float _1535 = exp2((-9.27999973297119140625) * _1465);
    float _1539 = ((isnan(_1535) ? _1533 : (isnan(_1533) ? _1535 : min(_1533, _1535))) * _1532) + _1531.y;
    vec3 _1548 = (_1484 * (((-1.03999996185302734375) * _1539) + _1531.z)) + vec3((1.03999996185302734375 * _1539) + _1531.w);
    vec3 _1493 = ((_1788 * (1.0 - _696)) * (vec3(1.0) - _1548)) * from_spot.z;
    float _1494 = dot(_1459, _206);
    float _1497 = dot(_1789, _1459);
    float _1498 = isnan(0.0) ? _1497 : (isnan(_1497) ? 0.0 : max(_1497, 0.0));
    float _1559 = _1468 * _1468;
    float _1563 = ((_1498 * _1498) * (_1559 - 1.0)) + 1.0;
    float _1569 = _1468 * _1468;
    float _1571 = 1.0 - _1569;
    float _1581 = (_1463 * sqrt(((_1465 * _1465) * _1571) + _1569)) + (_1465 * sqrt(((_1463 * _1463) * _1571) + _1569));
    vec3 _1511 = normalize(mix(reflect(-_206, _1789), _1789, vec3(_1468 * _1468)));
    vec3 _1640 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _1789.y)) + (scene.wall.data[2u].xyz * _1789.z)) + (scene.wall.data[3u].xyz * _1789.x)) + (scene.wall.data[4u].xyz * (_1789.x * _1789.y))) + (scene.wall.data[5u].xyz * (_1789.y * _1789.z))) + (scene.wall.data[6u].xyz * (((3.0 * _1789.z) * _1789.z) - 1.0))) + (scene.wall.data[7u].xyz * (_1789.x * _1789.z))) + (scene.wall.data[8u].xyz * ((_1789.x * _1789.x) - (_1789.y * _1789.y)));
    vec4 _1519 = textureLod(place_map, vec2(0.5 + (atan(_1511.x, -_1511.z) * 0.079577468335628509521484375), acos(clamp(_1511.y, -1.0, 1.0)) * 0.3183098733425140380859375), _1791 * 5.0);
    vec3 _1660 = _1519.xyz * _1519.w;
    vec4 _1670 = vec4(pow(vec3(1.0) - exp(-(((_1493 + ((_1484 + ((vec3(1.0) - _1484) * pow(1.0 - (isnan(0.0) ? _1494 : (isnan(_1494) ? 0.0 : max(_1494, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_1559 / ((3.1415927410125732421875 * _1563) * _1563))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _1581 : (isnan(_1581) ? 9.9999997473787516355514526367188e-05 : max(_1581, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _1463) * clamp(dot(_1790, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * sun_1)) + (((_1493 * mix(mix(max(_1640, vec3(0.0)), vec3(0.0), isnan(_1640)), _1640, isnan(vec3(0.0)))) + (_1548 * ((_1660 * _1660) * 16.0))) * _sampled.x))), vec3(0.454545438289642333984375)), from_spot.z);
    entryPointParam_skinFragment = _1670 * scene.to_sun.w;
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
} scene;

layout(location = 0) in vec4 corner_at;
layout(location = 0) out float entryPointParam_sunVertex_far;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1065 = vec4((vec4(corner_at.xyz * scene.reach, 1.0) * spvWorkaroundRowMajor(scene.world_from_model)).xyz, 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1065.x, -_1065.y, _1065.z, 1.0);
    entryPointParam_sunVertex_far = _1065.z;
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
    vec3 _1697 = fract(vec3(1.0, 255.0, 65025.0) * (clamp(from_far, 0.0, 1.0) * 0.999989986419677734375));
    vec2 _1702 = _1697.xy - (_1697.yz * vec2(0.0039215688593685626983642578125));
    vec3 _1996 = _1697;
    _1996.x = _1702.x;
    _1996.y = _1702.y;
    entryPointParam_sunFragment = vec4(_1996, 1.0);
}

)gles";
        return {};
    }
}
