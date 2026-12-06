// SPDX-License-Identifier: GPL-3.0-or-later
// The map's faces: placed by the camera's view and projection; objects that are hidden are
// moved out of view. Each object's flat colour and flags come from the state texture, a texel an
// object, so selecting and hiding never touch the vertices.
#version 440

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texel;
layout(location = 3) in vec2 luxel;
layout(location = 4) in float blend;
layout(location = 5) in uint object;
layout(location = 6) in vec4 light; // how the lighting preview lights it: vt::map::LightVertex_t

layout(location = 0) out vec2 v_texel;
layout(location = 1) out vec2 v_luxel;
layout(location = 2) out float v_blend;
layout(location = 3) out vec3 v_normal;
layout(location = 4) flat out vec4 v_state; // flat colour, and the flags in alpha
layout(location = 5) out vec3 v_world;
layout(location = 6) out vec4 v_light;
layout(location = 7) flat out vec4 v_tint; // the entity's rendercolor and opacity (map/RenderFx.h)

layout(std140, binding = 0) uniform Frame {
	mat4 viewProjection; // looking from the origin: positions go in relative to the eye
	vec4 eye;            // the eye, to float precision, and the rest of it in eyeLow
	vec4 mode;          // draw mode, selection tint, darker luxels, 1 when the selection's edges show
	vec4 selection;     // rgb
	vec4 selectionEdge; // rgb
	vec4 faceShade;     // xyz
	vec4 faceShadeBack; // xyz: faces turned toward -x, -y, -z
	vec4 state;         // the state texture's width, the most samples anisotropic filtering takes, and the row its tints start at
	vec4 instance;      // rgb, and how much of it func_instances' contents take
	vec4 pass;          // x 1: the 3D skybox, drawn from its own camera first; y 1: a mesh as read; z 1: sky faces show their own texture
	vec4 invalid;       // rgb, and how much of it broken solids' faces take
	vec4 eyeLow;        // what float precision leaves of the eye after eye
	vec4 lighting;      // the lighting preview's atlas width and height, brightness (times exposure), 1 (LDR) or 2 (HDR) when there is one
	vec4 fogColor;      // the lighting preview's fog: rgb, and the most it covers
	vec4 fogColor2;     // rgb, and 1 to blend to it by the view's direction
	vec4 fogDirection;  // xyz, and 1 when measured from the eye (else along the view)
	vec4 fogRange;      // start, end, 1 when there is fog; w 1: the light alone (mat_fullbright 2)
	vec4 viewForward;   // xyz; w: the lighting preview's mat_monitorgamma / 2.2
	vec4 grid;          // the 3D grid: spacing (0: none), world units a pixel covers per unit of distance, and at any distance
	vec4 gridColor;     // its lines: rgb, and how far toward it a line takes the face
	vec4 gridColor64;   // those every 64 units
	vec4 gridColor1024; // those every 1024
	vec4 worldGrid;     // the world grid's plane: spacing (0: none), how far it reaches from the eye, and where the point of it nearest the eye is along its axes
	vec4 worldGridAt;   // that point, from the eye
	vec4 worldGridU;    // the plane's axes
	vec4 worldGridV;
} frame;

layout(binding = 4) uniform sampler2D stateTexture;

// A position relative to the eye. Far from the map's origin a float has only a few thousandths
// of a unit to spare: multiplying by a matrix that holds the eye's position rounds each vertex
// differently every frame, and the picture shimmers as the camera moves. Near the eye this
// subtraction loses nothing.
vec3 eyeRelative(vec3 p) {
	return (p - frame.eye.xyz) - frame.eyeLow.xyz;
}

void main() {
	int n = int(object);
	int width = int(frame.state.x);
	v_state = texelFetch(stateTexture, ivec2(n % width, n / width), 0);
	v_tint = texelFetch(stateTexture, ivec2(n % width, n / width + int(frame.state.z)), 0);
	int flags = int(v_state.a * 255.0 + 0.5);
	v_texel = texel;
	v_luxel = luxel;
	v_blend = blend;
	v_normal = normal;
	v_world = position;
	v_light = light;
	// Not shown (or, while the 3D skybox is drawn, not in its room): outside every clip plane, so
	// the triangle is dropped.
	// A mesh as read (pass.y) leaves out the old shapes of objects edits have changed.
	bool shown = (flags & 1) != 0 && (frame.pass.x < 0.5 || (flags & 16) != 0) && (frame.pass.y < 0.5 || (frame.pass.y < 1.5 ? (flags & 32) == 0 : (flags & 128) == 0));
	gl_Position = shown ? frame.viewProjection * vec4(eyeRelative(position), 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
}
