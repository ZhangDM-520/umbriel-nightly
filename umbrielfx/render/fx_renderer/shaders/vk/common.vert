#version 450

layout(set = 0, binding = 0, std140) uniform VertUBO {
  mat4 proj;
  mat4 tex_proj;
};

layout(location = 0) out vec2 v_texcoord;

const vec2 VERTICES[4] = vec2[4](
  vec2(1.0, 0.0),
  vec2(0.0, 0.0),
  vec2(1.0, 1.0),
  vec2(0.0, 1.0)
);

void main() {
  vec2 pos = VERTICES[gl_VertexIndex];
  gl_Position = proj * vec4(pos, 0.0, 1.0);
  v_texcoord = (tex_proj * vec4(pos, 0.0, 1.0)).xy;
}
