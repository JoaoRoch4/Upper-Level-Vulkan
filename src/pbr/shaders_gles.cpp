// Written by python build.py --pbr from shaders/pbr/*.slang: change those.
#include <pbr/pbr.hpp>

namespace pbr::detail
{
    auto gles_text(std::string_view entry) -> std::string_view
    {
        if (entry == "skinVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg push Item_std430 23 112
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member unused 104 8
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
    vec2 unused;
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
    vec4 _1165 = vec4(corner_at.xyz * item.reach, 1.0);
    vec3 _1177 = vec3(dot(item.place.data[0], _1165), dot(item.place.data[1], _1165), dot(item.place.data[2], _1165));
    vec4 _135 = vec4(_1177, 1.0) * spvWorkaroundRowMajor(scene.clip_from_world);
    float _1184 = _135.w;
    gl_Position = vec4(_135.x, -_135.y, 0.5 * (_135.z + _1184), _1184);
    entryPointParam_skinVertex_place = _1177;
    entryPointParam_skinVertex_facing = corner_normal.xyz * mat3(cross(item.place.data[1].xyz, item.place.data[2].xyz), cross(item.place.data[2].xyz, item.place.data[0].xyz), cross(item.place.data[0].xyz, item.place.data[1].xyz));
    entryPointParam_skinVertex_along = vec4(corner_tangent.xyz * mat3(item.place.data[0].xyz, item.place.data[1].xyz, item.place.data[2].xyz), corner_tangent.w);
    entryPointParam_skinVertex_spot = vec3((corner_uv * item.laid.xy) + item.laid.zw, corner_at.w * item.tint.w);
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
// vkg push Item_std430 23 112
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member unused 104 8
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
    vec2 unused;
} item;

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
    vec3 _227 = normalize(from_along.xyz - (even * dot(from_along.xyz, even)));
    vec3 v = cross(even, _227) * (from_along.w * side);
    vec3 _240 = normalize(scene.eye.xyz - from_place);
    float _244 = dot(even, _240);
    float _245 = dot(even, scene.to_sun.xyz);
    bool shaded;
    if (scene.shadows > 0.0)
    {
        shaded = _245 > 0.0;
    }
    else
    {
        shaded = false;
    }
    vec2 _1190 = dFdx(from_spot.xy);
    vec2 _1193 = dFdy(from_spot.xy);
    vec2 spot;
    float sun_1;
    if (scene.relief > 0.0)
    {
        uvec2 _vecSize = uvec2(textureSize(arm_map, 0));
        vec2 size;
        vec2 _2029 = size;
        _2029.x = float(_vecSize.x);
        _2029.y = float(_vecSize.y);
        size = _2029;
        float _299 = scene.relief * smoothstep(0.0500000007450580596923828125, 0.4000000059604644775390625, _244);
        vec2 _1196 = _1190 * _2029;
        float _1197 = dot(_1196, _1196);
        vec2 _1198 = _1193 * _2029;
        float _1199 = dot(_1198, _1198);
        float _1202 = 0.5 * log2(isnan(_1199) ? _1197 : (isnan(_1197) ? _1199 : max(_1197, _1199)));
        float _1203 = isnan(0.0) ? _1202 : (isnan(_1202) ? 0.0 : max(_1202, 0.0));
        int _1215 = int(mix(28.0, 10.0, _244));
        float _1217 = 1.0 / float(_1215);
        vec2 _1228 = ((vec2(-dot(_240, _227), dot(_240, v)) / vec2(isnan(0.20000000298023223876953125) ? _244 : (isnan(_244) ? 0.20000000298023223876953125 : max(_244, 0.20000000298023223876953125)))) * _299) * _1217;
        vec4 _1235 = textureLod(arm_map, fract(from_spot.xy), _1203);
        float _1237 = _1235.z;
        float _1240;
        float _1241;
        float _1243;
        vec2 _1244;
        _1240 = _1237;
        _1241 = 1.0 - _1237;
        _1243 = 1.0;
        _1244 = from_spot.xy;
        float _1256;
        vec2 _1257;
        float _1258;
        float _1263;
        int _1266;
        int _1242 = 0;
        for (;;)
        {
            bool _1253;
            if (_1242 < _1215)
            {
                _1253 = _1243 > _1240;
            }
            else
            {
                _1253 = false;
            }
            if (!_1253)
            {
                break;
            }
            _1256 = _1243 - _1240;
            _1257 = _1244 + _1228;
            _1258 = _1243 - _1217;
            _1263 = textureLod(arm_map, fract(_1257), _1203).z;
            _1266 = _1242 + 1;
            _1240 = _1263;
            _1241 = _1256;
            _1242 = _1266;
            _1243 = _1258;
            _1244 = _1257;
            continue;
        }
        float _1269 = _1240 - _1243;
        float _1270 = _1269 + _1241;
        vec2 _1275 = _1244 - (_1228 * clamp(_1269 / (isnan(9.9999997473787516355514526367188e-05) ? _1270 : (isnan(_1270) ? 9.9999997473787516355514526367188e-05 : max(_1270, 9.9999997473787516355514526367188e-05))), 0.0, 1.0));
        float sun;
        if (shaded)
        {
            vec4 _1282 = textureLod(arm_map, fract(_1275), _1203);
            float _1284 = _1282.z;
            vec2 _1295 = (vec2(dot(scene.to_sun.xyz, _227), -dot(scene.to_sun.xyz, v)) / vec2(isnan(0.1500000059604644775390625) ? _245 : (isnan(_245) ? 0.1500000059604644775390625 : max(_245, 0.1500000059604644775390625)))) * _299;
            float _1297;
            _1297 = 0.0;
            float _1318;
            int _1321;
            int _1298 = 1;
            for (;;)
            {
                if (!(_1298 <= 10))
                {
                    break;
                }
                float _1308 = ((1.0 - _1284) * float(_1298)) * 0.100000001490116119384765625;
                float _1317 = (textureLod(arm_map, fract(_1275 + (_1295 * _1308)), _1203).z - _1284) - _1308;
                _1318 = isnan(_1317) ? _1297 : (isnan(_1297) ? _1317 : max(_1297, _1317));
                _1321 = _1298 + 1;
                _1297 = _1318;
                _1298 = _1321;
                continue;
            }
            sun = 1.0 - smoothstep(0.0199999995529651641845703125, 0.2199999988079071044921875, _1297);
        }
        else
        {
            sun = 1.0;
        }
        spot = fract(_1275);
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
        uvec2 _1333 = uvec2(textureSize(sun_map, 0));
        vec2 _1326;
        vec2 _2033 = _1326;
        _2033.x = float(_1333.x);
        _2033.y = float(_1333.y);
        _1326 = _2033;
        vec4 _1354 = vec4(from_place + ((even * (2.0 / (_2033.x * length(spvWorkaroundRowMajor(scene.sun_from_world)[0].xyz)))) * (1.39999997615814208984375 + (3.2999999523162841796875 * (1.0 - clamp(dot(even, scene.to_sun.xyz), 0.0, 1.0))))), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
        vec2 _1364 = ((vec2(0.5) + ((_1354.xy * 0.5) * vec2(1.0, scene.rows))) * _2033) - vec2(0.5);
        vec2 _1365 = floor(_1364);
        vec2 _1366 = _1364 - _1365;
        float _1368 = clamp(_1354.z, 0.0, 1.0);
        vec2 _1370 = vec2(2.0) - _1366;
        vec2 _1372 = vec2(1.0) + _1366;
        vec2 _1379 = ((_1365 - vec2(0.5)) + (vec2(1.0) / _1370)) / _2033;
        vec2 _1385 = ((_1365 + vec2(1.5)) + (_1366 / _1372)) / _2033;
        float _1386 = _1370.x;
        float _1387 = _1370.y;
        float _1392 = _1372.x;
        float _1401 = _1372.y;
        sun_2 = sun_1 * ((((((_1386 * _1387) * textureLod(sun_map, vec3(_1379, _1368), 0.0)) + ((_1392 * _1387) * textureLod(sun_map, vec3(vec2(_1385.x, _1379.y), _1368), 0.0))) + ((_1386 * _1401) * textureLod(sun_map, vec3(vec2(_1379.x, _1385.y), _1368), 0.0))) + ((_1392 * _1401) * textureLod(sun_map, vec3(_1385, _1368), 0.0))) * 0.111111111938953399658203125);
    }
    else
    {
        sun_2 = sun_1;
    }
    vec4 _sampled = textureGrad(arm_map, spot, _1190, _1193);
    vec4 _sampled_1 = textureGrad(color_map, spot, _1190, _1193);
    vec3 _635 = (pow(_sampled_1.xyz, vec3(2.2000000476837158203125)) * item.tint.xyz) * scene.paler;
    vec3 _1841 = mix(mix(min(_635, vec3(0.89999997615814208984375)), vec3(0.89999997615814208984375), isnan(_635)), _635, isnan(vec3(0.89999997615814208984375)));
    vec3 _1843 = even;
    vec3 _1421 = (textureGrad(normal_map, spot, _1190, _1193).xyz * 2.0) - vec3(1.0);
    vec2 _1423 = _1421.xy * ((scene.bumps * item.bumps) * smoothstep(0.0, 0.3499999940395355224609375, _244));
    vec3 _2038 = _1421;
    _2038.x = _1423.x;
    _2038.y = _1423.y;
    vec3 _1842 = normalize(((even * _2038.z) + (_227 * _2038.x)) + (v * _2038.y));
    float _1844 = clamp(_sampled.y * item.rough, 0.0500000007450580596923828125, 1.0);
    float _710;
    if (scene.relief > 0.0)
    {
        _710 = 0.0;
    }
    else
    {
        _710 = _sampled.z * item.metal;
    }
    float _1845 = _710;
    float _1441;
    do
    {
        if (scene.occlusion <= 0.0)
        {
            _1441 = 1.0;
            break;
        }
        uvec2 _1453 = uvec2(textureSize(arm_map, 0));
        vec2 _1442;
        vec2 _2041 = _1442;
        _2041.x = float(_1453.x);
        _2041.y = float(_1453.y);
        _1442 = _2041;
        float _1461 = log2(_2041.x / scene.occlusion);
        vec2 _1477 = _1190 * _2041;
        float _1478 = dot(_1477, _1477);
        vec2 _1479 = _1193 * _2041;
        float _1480 = dot(_1479, _1479);
        float _1483 = 0.5 * log2(isnan(_1480) ? _1478 : (isnan(_1478) ? _1480 : max(_1478, _1480)));
        float _1472;
        if (_1461 > (isnan(0.0) ? _1483 : (isnan(_1483) ? 0.0 : max(_1483, 0.0))))
        {
            _1472 = textureLod(arm_map, spot, _1461).x;
        }
        else
        {
            _1472 = _sampled.x;
        }
        _1441 = _1472;
        break;
    } while(false);
    float _771 = from_spot.z * mix(1.0, _sampled_1.w, item.clear);
    vec3 _1522 = normalize(scene.to_sun.xyz + _240);
    float _1525 = dot(_1842, scene.to_sun.xyz);
    float _1526 = isnan(0.0) ? _1525 : (isnan(_1525) ? 0.0 : max(_1525, 0.0));
    float _1527 = dot(_1842, _240);
    float _1528 = isnan(0.001000000047497451305389404296875) ? _1527 : (isnan(_1527) ? 0.001000000047497451305389404296875 : max(_1527, 0.001000000047497451305389404296875));
    float _1531 = _1844 * _1844;
    vec3 _1547 = mix(vec3(0.039999999105930328369140625), _1841, vec3(_1845));
    vec4 _1594 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _1844) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
    float _1595 = _1594.x;
    float _1596 = _1595 * _1595;
    float _1598 = exp2((-9.27999973297119140625) * _1528);
    float _1602 = ((isnan(_1598) ? _1596 : (isnan(_1596) ? _1598 : min(_1596, _1598))) * _1595) + _1594.y;
    vec3 _1611 = (_1547 * (((-1.03999996185302734375) * _1602) + _1594.z)) + vec3((1.03999996185302734375 * _1602) + _1594.w);
    vec3 _1556 = ((_1841 * (1.0 - _1845)) * (vec3(1.0) - _1611)) * _771;
    float _1557 = dot(_1522, _240);
    float _1560 = dot(_1842, _1522);
    float _1561 = isnan(0.0) ? _1560 : (isnan(_1560) ? 0.0 : max(_1560, 0.0));
    float _1622 = _1531 * _1531;
    float _1626 = ((_1561 * _1561) * (_1622 - 1.0)) + 1.0;
    float _1632 = _1531 * _1531;
    float _1634 = 1.0 - _1632;
    float _1644 = (_1526 * sqrt(((_1528 * _1528) * _1634) + _1632)) + (_1528 * sqrt(((_1526 * _1526) * _1634) + _1632));
    vec3 _1574 = normalize(mix(reflect(-_240, _1842), _1842, vec3(_1531 * _1531)));
    vec3 _1703 = (((((((scene.wall.data[0u].xyz + (scene.wall.data[1u].xyz * _1842.y)) + (scene.wall.data[2u].xyz * _1842.z)) + (scene.wall.data[3u].xyz * _1842.x)) + (scene.wall.data[4u].xyz * (_1842.x * _1842.y))) + (scene.wall.data[5u].xyz * (_1842.y * _1842.z))) + (scene.wall.data[6u].xyz * (((3.0 * _1842.z) * _1842.z) - 1.0))) + (scene.wall.data[7u].xyz * (_1842.x * _1842.z))) + (scene.wall.data[8u].xyz * ((_1842.x * _1842.x) - (_1842.y * _1842.y)));
    vec4 _1582 = textureLod(place_map, vec2(0.5 + (atan(_1574.x, -_1574.z) * 0.079577468335628509521484375), acos(clamp(_1574.y, -1.0, 1.0)) * 0.3183098733425140380859375), _1844 * 5.0);
    vec3 _1723 = _1582.xyz * _1582.w;
    vec3 _1728 = -((((_1556 + ((_1547 + ((vec3(1.0) - _1547) * pow(1.0 - (isnan(0.0) ? _1557 : (isnan(_1557) ? 0.0 : max(_1557, 0.0))), 5.0))) * ((3.1415927410125732421875 * (_1622 / ((3.1415927410125732421875 * _1626) * _1626))) * (0.5 / (isnan(9.9999997473787516355514526367188e-05) ? _1644 : (isnan(_1644) ? 9.9999997473787516355514526367188e-05 : max(_1644, 9.9999997473787516355514526367188e-05))))))) * (((scene.sunlight.xyz * _1526) * clamp(dot(_1843, scene.to_sun.xyz) * 8.0, 0.0, 1.0)) * sun_2)) + (((_1556 * mix(mix(max(_1703, vec3(0.0)), vec3(0.0), isnan(_1703)), _1703, isnan(vec3(0.0)))) + (_1611 * ((_1723 * _1723) * 16.0))) * _1441)) + (_1841 * item.glow));
    entryPointParam_skinFragment = vec4(pow(vec3(1.0) - exp(_1728), vec3(0.454545438289642333984375)), _771) * scene.to_sun.w;
}

)gles";
        if (entry == "sunVertex") return R"gles(// vkg 1
// vkg stage vertex
// vkg binding scene uniform_buffer 3 Scene_std140
// vkg push Item_std430 23 112
// vkg member place 0 48
// vkg member tint 48 16
// vkg member laid 64 16
// vkg member reach 80 4
// vkg member rough 84 4
// vkg member metal 88 4
// vkg member glow 92 4
// vkg member clear 96 4
// vkg member bumps 100 4
// vkg member unused 104 8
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
    vec2 unused;
} item;

layout(location = 0) in vec4 corner_at;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _1742 = vec4(corner_at.xyz * item.reach, 1.0);
    vec4 _1133 = vec4(vec3(dot(item.place.data[0], _1742), dot(item.place.data[1], _1742), dot(item.place.data[2], _1742)), 1.0) * spvWorkaroundRowMajor(scene.sun_from_world);
    gl_Position = vec4(_1133.x, -_1133.y, _1133.z, 1.0);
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
