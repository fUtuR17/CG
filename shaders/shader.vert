#version 450

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec3 in_normal;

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

layout(location = 0) out vec2 out_uv;

layout(location = 1) out vec3 out_world_position;
layout(location = 2) out vec3 out_world_normal;

void main()
{
    vec4 world_position =
        object.model * vec4(in_position, 1.0);

    // Обратная транспонированная матрица нужна для правильного
    // преобразования нормалей при неравномерном масштабе.
    mat3 normal_matrix =
        transpose(inverse(mat3(object.model)));

    out_uv = in_uv;
    out_world_position = world_position.xyz;
    out_world_normal =
        normalize(normal_matrix * in_normal);

    gl_Position =
        scene.view_projection * world_position;
}