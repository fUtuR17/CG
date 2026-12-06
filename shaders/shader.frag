#version 450

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec3 in_world_position;
layout(location = 2) in vec3 in_world_normal;

layout(location = 0) out vec4 out_color;

layout(std140, set = 0, binding = 0) uniform SceneUniforms {
    mat4 view_projection;
    vec4 camera_position;
    vec4 directional_light_direction;
    vec4 directional_light_color;
    vec4 ambient_light;
    uvec4 light_counts;
    mat4 light_view_projection;
} scene;

layout(std140, set = 1, binding = 0) uniform ModelUniforms {
    mat4 model;
    vec4 specular;
    vec4 material_parameters;
} object;

layout(set = 0, binding = 3) uniform sampler2DShadow shadow_map;

layout(set = 1, binding = 1) uniform sampler2D albedo_texture;
layout(push_constant) uniform TextureEffect {
    float time;
    uint animated;
} effect;

vec3 sampleAlbedo()
{
    vec3 base = texture(albedo_texture, in_uv).rgb;
    if (effect.animated == 0) {
        return base;
    }
    vec2 offset = 0.2 * vec2(sin(effect.time), cos(effect.time));
    vec3 second = texture(albedo_texture, in_uv * 2.0 + offset).rgb;
    float tint = 0.5 + 0.5 * sin(effect.time * 2.0);
    vec3 modulation = mix(vec3(0.65, 1.0, 0.8), vec3(1.0, 0.7, 1.0), tint);
    return mix(base, second, 0.5) * modulation;
}

struct PointLight {
    vec4 position;
    vec4 color;
};

layout(std430, set = 0, binding = 1) readonly buffer PointLights {
    PointLight point_lights[];
};

struct SpotLight {
    vec4 position;
    vec4 direction;
    vec4 color;
    vec4 angles;
};

layout(std430, set = 0, binding = 2) readonly buffer SpotLights {
    SpotLight spot_lights[];
};

vec3 calculate_point_light(
    PointLight light,
    vec3 normal,
    vec3 view_direction,
    vec3 albedo)
{
    vec3 to_light =
        light.position.xyz - in_world_position;

    float distance_to_light =
        max(length(to_light), 0.001);

    vec3 light_direction =
        to_light / distance_to_light;

    float diffuse_factor = max(
        dot(normal, light_direction),
        0.0
    );

    float specular_factor = 0.0;

    if (diffuse_factor > 0.0) {
        vec3 halfway_direction = normalize(
            light_direction + view_direction
        );

        specular_factor = pow(
            max(dot(normal, halfway_direction), 0.0),
            max(object.material_parameters.x, 1.0)
        );
    }

    // Закон обратных квадратов: I / r^2.
    float attenuation =
        light.color.a /
        (distance_to_light * distance_to_light);

    vec3 diffuse =
        albedo *
        light.color.rgb *
        diffuse_factor;

    vec3 specular =
        object.specular.rgb *
        light.color.rgb *
        specular_factor;

    return (diffuse + specular) * attenuation;
}

vec3 calculate_spot_light(
    SpotLight light,
    vec3 normal,
    vec3 view_direction,
    vec3 albedo)
{
    vec3 to_light =
        light.position.xyz - in_world_position;

    float distance_to_light =
        max(length(to_light), 0.001);

    vec3 light_direction =
        to_light / distance_to_light;

    vec3 safe_spot_direction = light.direction.xyz;

    if (length(safe_spot_direction) < 0.001) {
        safe_spot_direction = vec3(0.0, -1.0, 0.0);
    } else {
        safe_spot_direction = normalize(safe_spot_direction);
    }

    // Вектор от прожектора к фрагменту.
    vec3 from_light_direction = -light_direction;

    float theta = dot(
        from_light_direction,
        safe_spot_direction
    );

    float inner_angle = min(light.angles.x, light.angles.y);
    float outer_angle = max(light.angles.x, light.angles.y);

    float inner_cos = cos(radians(inner_angle));
    float outer_cos = cos(radians(outer_angle));

    float cone_factor;

    if (abs(inner_cos - outer_cos) < 0.0001) {
        cone_factor = theta >= inner_cos ? 1.0 : 0.0;
    } else {
        cone_factor = smoothstep(
            outer_cos,
            inner_cos,
            theta
        );
    }

    if (cone_factor <= 0.0) {
        return vec3(0.0);
    }

    float diffuse_factor = max(
        dot(normal, light_direction),
        0.0
    );

    float specular_factor = 0.0;

    if (diffuse_factor > 0.0) {
        vec3 halfway_direction = normalize(
            light_direction + view_direction
        );

        specular_factor = pow(
            max(dot(normal, halfway_direction), 0.0),
            max(object.material_parameters.x, 1.0)
        );
    }

    float attenuation =
        light.color.a /
        (distance_to_light * distance_to_light);

    vec3 diffuse =
        albedo *
        light.color.rgb *
        diffuse_factor;

    vec3 specular =
        object.specular.rgb *
        light.color.rgb *
        specular_factor;

    return
        (diffuse + specular) *
        attenuation *
        cone_factor;
}

float sunVisibility()
{
    vec4 light_clip = scene.light_view_projection * vec4(in_world_position, 1.0);
    vec3 projected = light_clip.xyz / light_clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;
    // Vulkan depth уже в [0, 1]. Вне объёма карты считаем поверхность освещённой.
    if (projected.z <= 0.0 || projected.z >= 1.0 ||
        any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        return 1.0;
    }
    return texture(shadow_map, vec3(uv, projected.z));
}

void main()
{
    vec3 normal = normalize(in_world_normal);
    vec3 albedo = sampleAlbedo();

    // В структуре хранится направление движения лучей.
    // Для освещения нужен вектор от поверхности к источнику.
    vec3 light_direction = normalize(
        -scene.directional_light_direction.xyz
    );

    vec3 view_direction = normalize(
        scene.camera_position.xyz - in_world_position
    );

    // Промежуточный вектор модели Блинна–Фонга.
    vec3 halfway_direction = normalize(
        light_direction + view_direction
    );

    // Поверхность повернута к источнику света
    float diffuse_factor = max(
        dot(normal, light_direction),
        0.0
    );

    float shininess = max(
        object.material_parameters.x,
        1.0
    );

    float specular_factor = 0.0;

    // Расчет яркости блика
    // Блик не должен появляться на стороне,
    // отвёрнутой от источника.
    if (diffuse_factor > 0.0) {
        specular_factor = pow(
            max(dot(normal, halfway_direction), 0.0),
            shininess
        );
    }

    vec3 light_color =
        scene.directional_light_color.rgb;

    float light_intensity =
        scene.directional_light_color.a;

    vec3 ambient =
        albedo *
        scene.ambient_light.rgb *
        scene.ambient_light.a;

    vec3 diffuse =
        albedo *
        light_color *
        light_intensity *
        diffuse_factor;

    vec3 specular =
        object.specular.rgb *
        light_color *
        light_intensity *
        specular_factor;

    vec3 point_lighting = vec3(0.0);

    for (uint i = 0; i < scene.light_counts.x; ++i) {
        point_lighting += calculate_point_light(
            point_lights[i],
            normal,
            view_direction,
            albedo
        );
    }

    vec3 spot_lighting = vec3(0.0);

    for (uint i = 0; i < scene.light_counts.y; ++i) {
        spot_lighting += calculate_spot_light(
            spot_lights[i],
            normal,
            view_direction,
            albedo
        );
    }

    vec3 final_color =
        ambient +
        (diffuse + specular) * sunVisibility() +
        point_lighting +
        spot_lighting;

    out_color = vec4(final_color, 1.0);
}
