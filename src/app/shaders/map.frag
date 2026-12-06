// SPDX-License-Identifier: GPL-3.0-or-later
// The colour of a point on a face, step by step as vt::map::ShadeFragment (core/map/Shade.cpp)
// works it out; keep the two in step.
#version 440

layout(location = 0) in vec2 v_texel;
layout(location = 1) in vec2 v_luxel;
layout(location = 2) in float v_blend;
layout(location = 3) in vec3 v_normal;
layout(location = 4) flat in vec4 v_state;
layout(location = 5) in vec3 v_world;
layout(location = 6) in vec4 v_light;
layout(location = 7) flat in vec4 v_tint;

layout(location = 0) out vec4 fragColor;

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
	vec4 viewForward;   // xyz; w: the lighting preview's mat_monitorgamma / 2.2 (1: none)
	vec4 grid;          // the 3D grid: spacing (0: none), world units a pixel covers per unit of distance, and at any distance
	vec4 gridColor;     // its lines: rgb, and how far toward it a line takes the face
	vec4 gridColor64;   // those every 64 units
	vec4 gridColor1024; // those every 1024
	vec4 worldGrid;     // the world grid's plane: spacing (0: none), how far it reaches from the eye, and where the point of it nearest the eye is along its axes
	vec4 worldGridAt;   // that point, from the eye
	vec4 worldGridU;    // the plane's axes
	vec4 worldGridV;
} frame;

layout(std140, binding = 1) uniform Material {
	vec4 color;   // $color, and $alpha in w
	vec4 options; // alpha test reference (below 0: none), see-through (1 blended, 2 additive), blend to base2, missing
	vec4 size;    // the base texture's size, then base2's, in texels
	vec4 kind;    // 1: the object's colour (entity boxes), has a base texture, has base2
	vec4 extra;   // 1: a sky face, showing the map's sky; times the object's colour; unlit; times the vertex's colour (particles: 2 weighted by alpha, 3 by the vertex's alpha)
	vec4 selfIllum; // $selfillumtint, and 1 when it glows by its base texture's alpha
	vec4 uvTransform; // $basetexturetransform: u' = a*u + b*v + tx, v' = c*u + d*v + ty (a b c d)
	vec4 uvOffset;    // tx ty; z 1: a brush face's (the 3D grid shows on it)
	vec4 refraction;  // 1: Refract or Water (base is its normal map, base2 its tint texture); 1: the reflection's pass, else the tint's; 1: reflects; 1: reflects the sky, not env_cubemap
	vec4 refractTint; // rgb
	vec4 envTint;     // rgb; w: SpriteCard's $addself (particles)
	vec4 detail;          // $detailblendmode (below 0: no detail), $detailblendfactor, $detailscale u v
	vec4 detailTransform; // $detailtexturetransform: a b c d
	vec4 detailOffset;    // tx ty, and the detail texture's size
	vec4 pointSampling;   // base, base2, detail
} material;

layout(binding = 2) uniform sampler2D base;
layout(binding = 3) uniform sampler2D base2;

// The map's sky, as sky::Sample reads it (and sky.frag draws it).
layout(std140, binding = 6) uniform Sky {
	vec4 faceRight[6];  // each face's image right edge direction (sky::Basis)
	vec4 faceUp[6];     // and its top
	vec4 transform[6];  // a b c d: u' = a*u + b*v + tx, v' = c*u + d*v + ty
	vec4 translate[6];  // tx, ty; 1 when the face has an image; [0].w: 1 when there's a sky; [1].w: 1 when envAtlas holds env_cubemap's stand-in
} sky;

layout(binding = 7) uniform sampler2D skyFace0;
layout(binding = 8) uniform sampler2D skyFace1;
layout(binding = 9) uniform sampler2D skyFace2;
layout(binding = 10) uniform sampler2D skyFace3;
layout(binding = 11) uniform sampler2D skyFace4;
layout(binding = 12) uniform sampler2D skyFace5;
layout(binding = 13) uniform sampler2D lightmap; // the lighting preview's atlas: linear light, 1 fully lit
layout(binding = 14) uniform sampler2D envAtlas; // env_cubemap's stand-in, faces rt bk lf over ft up dn
layout(binding = 15) uniform sampler2D detailTexture; // $detail

const float MODE_WIREFRAME = 0.0;
const float MODE_FLAT = 1.0;
const float MODE_TEXTURED_SHADED = 3.0;
const float MODE_LIGHTMAP_GRID = 4.0;
const float MODE_LIGHTING = 5.0;

// How near a plane of a grid level the point is, in pixels along the face, as
// vt::map::AddGrid's line: a plane the face lies in (or nearly) draws no line on it.
float gridLine(float c, float spacing, float across, float pixel) {
	if (across < 0.02) {
		return 0.0;
	}
	float d = abs(c - spacing * floor(c / spacing + 0.5)) / across;
	return clamp(1.5 - d / pixel, 0.0, 1.0);
}

// The 3D grid's lines over a brush face, as vt::map::AddGrid lays them.
vec3 addGrid(vec3 color, vec3 n) {
	vec3 dir = v_world - frame.eye.xyz - frame.eyeLow.xyz;
	float pixel = length(dir) * frame.grid.y + frame.grid.z;
	if (pixel <= 0.0) {
		return color;
	}
	vec3 across = sqrt(max(vec3(1.0) - n * n, vec3(0.0)));
	float g = frame.grid.x;
	// On a light face the lines go dark (a quarter of their colour), so they show on both.
	float shade = dot(color, vec3(0.2126, 0.7152, 0.0722)) > 0.5 ? 0.25 : 1.0;
	for (int level = 0; level < 3; level++) {
		float spacing = level == 0 ? g : (level == 1 ? 64.0 : 1024.0);
		if (level > 0 && spacing <= g) {
			continue;
		}
		vec4 c = level == 0 ? frame.gridColor : (level == 1 ? frame.gridColor64 : frame.gridColor1024);
		float fade = clamp((spacing / pixel - 4.0) / 4.0, 0.0, 1.0);
		float l = max(max(gridLine(v_world.x, spacing, across.x, pixel), gridLine(v_world.y, spacing, across.y, pixel)), gridLine(v_world.z, spacing, across.z, pixel));
		color += (c.rgb * shade - color) * (c.a * fade * l);
	}
	return color;
}

// The face a direction hits: rt bk lf ft up dn as 0-5, as sky::Project picks it.
int skyFaceOf(vec3 d, out float major) {
	vec3 a = abs(d);
	if (a.x >= a.y && a.x >= a.z) {
		major = a.x;
		return d.x >= 0.0 ? 0 : 2;
	}
	if (a.y >= a.z) {
		major = a.y;
		return d.y >= 0.0 ? 1 : 3;
	}
	major = a.z;
	return d.z >= 0.0 ? 4 : 5;
}

vec3 skyColour(vec3 d) {
	float major;
	int f = skyFaceOf(d, major);
	if (major <= 0.0 || sky.translate[f].z < 0.5) {
		return vec3(0.0);
	}
	float s = dot(d, sky.faceRight[f].xyz) / major;
	float t = dot(d, sky.faceUp[f].xyz) / major;
	vec2 uv = vec2((s + 1.0) * 0.5, (1.0 - t) * 0.5);
	vec4 m = sky.transform[f];
	vec2 shown = vec2(m.x * uv.x + m.y * uv.y, m.z * uv.x + m.w * uv.y) + sky.translate[f].xy;
	if (f == 0) return textureLod(skyFace0, shown, 0.0).rgb;
	if (f == 1) return textureLod(skyFace1, shown, 0.0).rgb;
	if (f == 2) return textureLod(skyFace2, shown, 0.0).rgb;
	if (f == 3) return textureLod(skyFace3, shown, 0.0).rgb;
	if (f == 4) return textureLod(skyFace4, shown, 0.0).rgb;
	return textureLod(skyFace5, shown, 0.0).rgb;
}

// env_cubemap's stand-in in a direction, as sky::Sample reads a cube with no transforms.
vec3 envColour(vec3 d) {
	float major;
	int f = skyFaceOf(d, major);
	if (major <= 0.0) {
		return vec3(0.0);
	}
	float s = dot(d, sky.faceRight[f].xyz) / major;
	float t = dot(d, sky.faceUp[f].xyz) / major;
	// Kept half a texel inside its face, so the filter doesn't reach the next one over.
	vec2 inset = 0.5 / vec2(textureSize(envAtlas, 0)) * vec2(3.0, 2.0);
	vec2 uv = clamp(vec2((s + 1.0) * 0.5, (1.0 - t) * 0.5), inset, vec2(1.0) - inset);
	vec2 cell = vec2(float(f % 3), float(f / 3));
	return textureLod(envAtlas, (cell + uv) / vec2(3.0, 2.0), 0.0).rgb;
}

// A texture at a texel position (in its full-size texels) as vt::map::SampleFiltered samples it:
// once at the gradient's mip level, or with anisotropy up to that many times along the pixel's
// footprint at a finer level, averaged.
vec4 sampleFiltered(sampler2D tex, vec2 texel, vec2 size, vec2 across, vec2 down, bool pointSample) {
	vec2 full = max(size, vec2(1.0));
	float most = frame.state.y;
	if (pointSample || most <= 1.0) {
		return texture(tex, texel / full);
	}
	float lengthAcross = length(across);
	float lengthDown = length(down);
	float major = max(lengthAcross, lengthDown);
	float minor = min(lengthAcross, lengthDown);
	vec2 axis = lengthAcross >= lengthDown ? across : down;
	float count = max(1.0, minor > 0.0 ? min(ceil(major / minor), most) : most);
	float span = max(major / count, minor);
	// The level in the texture as uploaded, which may start below its full size.
	float lod = (span > 1.0 ? log2(span) : 0.0) - log2(full.x / float(textureSize(tex, 0).x));
	vec4 sum = vec4(0.0);
	for (int i = 0; i < 16; i++) {
		if (float(i) >= count) {
			break;
		}
		float t = (float(i) + 0.5) / count - 0.5;
		sum += textureLod(tex, (texel + axis * t) / full, lod);
	}
	return sum / count;
}

// $detail where the base's (unmoved) coordinates are, as vt::map::SampleDetail.
vec4 sampleDetail(vec2 uv, vec2 across, vec2 down) {
	vec2 full = max(material.size.xy, vec2(1.0));
	vec2 size = max(material.detailOffset.zw, vec2(1.0));
	vec2 scale = material.detail.zw * size;
	mat2 turn = mat2(material.detailTransform.x, material.detailTransform.z, material.detailTransform.y, material.detailTransform.w);
	vec2 texel = (turn * uv + material.detailOffset.xy) * scale;
	vec2 detailAcross = (turn * (across / full)) * scale;
	vec2 detailDown = (turn * (down / full)) * scale;
	return sampleFiltered(detailTexture, texel, size, detailAcross, detailDown, material.pointSampling.z > 0.5);
}

// $detailblendmode's combinations before light, as vt::map::CombineDetail.
vec4 combineDetail(vec4 color, vec4 detail, int mode, float amount) {
	if (mode == 0 || mode == 7) {
		color.rgb *= vec3(1.0) + (2.0 * detail.rgb - vec3(1.0)) * amount;
	} else if (mode == 1) {
		color.rgb += detail.rgb * amount;
	} else if (mode == 2) {
		color.rgb += (detail.rgb - color.rgb) * amount * detail.a;
	} else if (mode == 3) {
		color += (detail - color) * amount;
	} else if (mode == 4) {
		color.rgb = detail.rgb + (color.rgb - detail.rgb) * color.a;
	} else if (mode == 8) {
		color.rgb += (color.rgb * detail.rgb - color.rgb) * amount;
	} else if (mode == 9) {
		color.a += (color.a * detail.a - color.a) * amount;
	}
	return color;
}

// What a Refract or Water face does to what is behind it, as vt::map::ShadeRefract: the tint
// (drawn as a multiply) or, in the reflection's pass, the reflection (added).
vec4 shadeRefract(vec2 across, vec2 down, vec3 face) {
	vec2 full = max(material.size.xy, vec2(1.0));
	vec2 uv = v_texel / full;
	vec3 normal = face;
	if (material.kind.y > 0.5) {
		mat2 turn = mat2(material.uvTransform.x, material.uvTransform.z, material.uvTransform.y, material.uvTransform.w);
		vec2 movedTexel = (turn * uv + material.uvOffset.xy) * full;
		vec4 bump = sampleFiltered(base, movedTexel, material.size.xy, across, down, material.pointSampling.x > 0.5);
		vec3 side = abs(face.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
		vec3 tangentU = normalize(cross(face, side));
		vec3 tangentV = cross(face, tangentU);
		normal = normalize(tangentU * (bump.x * 2.0 - 1.0) + tangentV * (bump.y * 2.0 - 1.0) + face * (bump.z * 2.0 - 1.0));
	}
	vec3 tint = material.refractTint.rgb;
	if (material.kind.z > 0.5) {
		tint *= sampleFiltered(base2, uv * max(material.size.zw, vec2(1.0)), material.size.zw, across, down, material.pointSampling.y > 0.5).rgb;
	}
	vec3 reflection = vec3(0.0);
	vec3 dir = v_world - frame.eye.xyz;
	if (material.refraction.z > 0.5 && length(dir) > 1e-6) {
		vec3 view = normalize(dir);
		float facing = max(0.0, -dot(view, normal));
		float fresnel = 0.1 + 0.9 * pow(1.0 - facing, 5.0);
		vec3 reflected = view - normal * (2.0 * dot(view, normal));
		bool fromSky = material.refraction.w > 0.5 || sky.translate[1].w < 0.5;
		vec3 env = !fromSky ? envColour(reflected) : sky.translate[0].w > 0.5 ? skyColour(reflected) : vec3(0.25);
		reflection = env * material.envTint.rgb * fresnel;
	}
	int flags = int(v_state.a * 255.0 + 0.5);
	if ((flags & 2) != 0) {
		tint = mix(tint, frame.selection.rgb, frame.mode.y);
	}
	return material.refraction.y > 0.5 ? vec4(reflection, 1.0) : vec4(tint, 1.0);
}

float faceShade(vec3 n) {
	// Each axis's brightness by the side the face is turned to (Hammer++ darkens -x and -y).
	vec3 shade = mix(frame.faceShadeBack.xyz, frame.faceShade.xyz, step(0.0, n));
	return dot(n * n, shade);
}

void main() {
	// How far the texture moves a pixel across and down, taken here where every pixel of the
	// quad runs the same code.
	vec2 across = dFdx(v_texel);
	vec2 down = dFdy(v_texel);
	float mode = material.kind.x > 0.5 ? MODE_FLAT : frame.mode.x;
	vec4 color = vec4(v_state.rgb, 1.0);
	float glow = 0.0;    // $selfillum's mask: the base texture's alpha
	vec3 albedo = vec3(0.0); // the texture's colour, before light
	vec4 detail = vec4(0.0); // $detail where the point is
	int detailMode = int(floor(material.detail.x + 0.5));
	bool hasDetail = material.detail.x > -0.5;
	vec3 n = normalize(v_normal);
	bool textured = mode != MODE_FLAT && mode != MODE_WIREFRAME;
	if (textured && v_tint.a < 1.0) {
		// The entity's opacity as a screen door, as vt::map::IsScreenDoorPixel: a pixel in a
		// fixed 4x4 pattern drawn or not.
		const int bayer[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
		int level = (int(v_tint.a * 255.0 + 0.5) * 16 + 127) / 255;
		ivec2 p = ivec2(gl_FragCoord.xy) & 3;
		if (bayer[p.y * 4 + p.x] >= level) {
			discard;
		}
	}
	if (textured && material.refraction.x > 0.5) {
		fragColor = shadeRefract(across, down, n);
		return;
	}
	bool skyFace = material.extra.x > 0.5 && sky.translate[0].w > 0.5 && frame.pass.z < 0.5;
	if (textured && skyFace) {
		// Hammer++ shows the map's sky where its sky faces are, the way the game does.
		color = vec4(skyColour(v_world - frame.eye.xyz), 1.0);
	} else if (textured) {
		vec2 uv = v_texel / max(material.size.xy, vec2(1.0));
		// The base texture's transform, in its texels (as vt::map::ShadeFragment's).
		vec2 full = max(material.size.xy, vec2(1.0));
		mat2 turn = mat2(material.uvTransform.x, material.uvTransform.z, material.uvTransform.y, material.uvTransform.w);
		vec2 movedTexel = (turn * uv + material.uvOffset.xy) * full;
		mat2 turnTexels = mat2(material.uvTransform.x, material.uvTransform.z * full.y / full.x, material.uvTransform.y * full.x / full.y, material.uvTransform.w);
		vec2 movedAcross = turnTexels * across;
		vec2 movedDown = turnTexels * down;
		if (material.options.w > 0.5) {
			// Source's missing texture: magenta and black, four squares a texture.
			ivec2 square = ivec2(floor(uv * 4.0));
			color = ((square.x + square.y) & 1) == 0 ? vec4(1.0, 0.0, 1.0, 1.0) : vec4(0.0, 0.0, 0.0, 1.0);
		} else if (material.kind.y > 0.5) {
			color = sampleFiltered(base, movedTexel, material.size.xy, movedAcross, movedDown, material.pointSampling.x > 0.5);
			if (material.options.z > 0.5 && material.kind.z > 0.5) {
				vec4 second = sampleFiltered(base2, v_texel, material.size.zw, across, down, material.pointSampling.y > 0.5);
				color = mix(color, second, v_blend);
			}
		} else {
			color = vec4(1.0);
		}
		if (hasDetail) {
			detail = sampleDetail(uv, across, down);
			color = combineDetail(color, detail, detailMode, material.detail.y);
		}
		if (material.options.x >= 0.0 && color.a < material.options.x) {
			discard;
		}
		color.rgb *= material.color.rgb;
		color.rgb *= v_tint.rgb; // the entity's rendercolor
		if (material.extra.y > 0.5) {
			color.rgb *= v_state.rgb;
		}
		if (material.extra.w > 0.5) {
			// A particle's own colour and alpha, as vt::map::ShadeFragment's m_bVertexColor.
			color.rgb *= v_normal;
			color.a *= v_blend;
			if (material.extra.w > 1.5) {
				// Weighted by alpha here, before the target clamps it, so an overbright counts
				// (ShadeMaterial_t::m_bPremultiplied; 3: $addoverblend, by the vertex's alpha alone).
				float weight = material.extra.w > 2.5 ? v_blend : color.a;
				color.rgb *= weight * (1.0 + material.envTint.w);
			}
		}
		if (mode == MODE_LIGHTING && frame.fogRange.w > 0.5 && material.extra.z < 0.5) {
			// mat_fullbright 2, as vt::map::ShadeFragment: a colourless monotone.
			color.rgb = vec3(0.5);
		}
		glow = material.selfIllum.w > 0.5 ? color.a : 0.0;
		albedo = color.rgb;
		color.a = material.options.y > 0.5 ? color.a * material.color.a : material.color.a;
		if (mode == MODE_LIGHTMAP_GRID && material.extra.z < 0.5) {
			ivec2 square = ivec2(floor(v_luxel));
			color.rgb *= ((square.x + square.y) & 1) != 0 ? frame.mode.z : 1.0;
		}
	}
	// The kinds of vt::map::LightVertex_t: none, the atlas, the vertex's own, fullbright.
	float kind = v_light.w;
	bool vertexLit = kind > 1.5 && kind < 2.5;
	if (mode == MODE_LIGHTING && (material.extra.z < 0.5 || vertexLit) && !skyFace) {
		vec3 light = vec3(0.0);
		bool lit = false;
		if (kind > 0.5 && kind < 1.5 && frame.lighting.w > 0.5 && frame.lighting.x > 0.0) {
			light = texture(lightmap, v_light.xy / frame.lighting.xy).rgb;
			lit = true;
		} else if (vertexLit) {
			light = v_light.rgb;
			lit = true;
		}
		if (lit) {
			// vt::map::LightFactor: Source's overbright of 2, in gamma 2.2; with HDR, linear times
			// HDR_LIGHTMAP_SCALE (2).
			if (frame.lighting.w > 1.5) {
				color.rgb *= pow(max(light * frame.lighting.z * 2.0, vec3(0.0)), vec3(1.0 / 2.2));
			} else {
				color.rgb *= 2.0 * pow(max(light * frame.lighting.z * 0.5, vec3(0.0)), vec3(1.0 / 2.2));
			}
			// Self-illuminated: toward the texture times the tint, by the mask, as the game.
			color.rgb = mix(color.rgb, albedo * material.selfIllum.rgb, glow);
		} else if (kind < 0.5 || frame.lighting.w < 0.5 || (kind < 1.5 && frame.lighting.x <= 0.0)) {
			// Not baked (yet): the shaded look. Fullbright faces (tool textures) stay as they are.
			color.rgb *= faceShade(n);
		}
	}
	if (textured && hasDetail && (detailMode == 5 || detailMode == 6)) {
		// Added after the light, so the detail glows (6's fade by threshold taken as 5's add).
		color.rgb += detail.rgb * material.detail.y;
	}
	// A modulate decal multiplies a surface fogged already: it takes none of its own.
	if (textured && mode != MODE_LIGHTMAP_GRID && frame.fogRange.z > 0.5 && !skyFace && material.options.y < 2.5) {
		// env_fog_controller's fog, as vt::map::ShadeFragment adds it.
		vec3 dir = v_world - frame.eye.xyz - frame.eyeLow.xyz;
		float distance = frame.fogDirection.w > 0.5 ? length(dir) : dot(dir, frame.viewForward.xyz);
		float amount = clamp((distance - frame.fogRange.x) / max(frame.fogRange.y - frame.fogRange.x, 1e-3), 0.0, 1.0) * frame.fogColor.w;
		vec3 fogColour = frame.fogColor.rgb;
		if (frame.fogColor2.w > 0.5 && length(dir) > 1e-6) {
			float t = 0.5 * (1.0 + dot(normalize(dir), frame.fogDirection.xyz));
			fogColour = mix(frame.fogColor2.rgb, frame.fogColor.rgb, t);
		}
		if (material.extra.w > 1.5) {
			// Weighted as the colour is: what is laid over fogs by its alpha, what is added fades out.
			fogColour *= material.options.y > 1.5 ? 0.0 : color.a;
		}
		color.rgb = mix(color.rgb, fogColour, amount);
	}
	if (mode == MODE_LIGHTING && frame.viewForward.w > 0.0 && frame.viewForward.w != 1.0) {
		// mat_monitorgamma, last of all as the game's gamma ramp.
		color.rgb = pow(max(color.rgb, vec3(0.0)), vec3(frame.viewForward.w));
	}
	if ((mode == MODE_FLAT || mode == MODE_TEXTURED_SHADED) && material.extra.z < 0.5) {
		color.rgb *= faceShade(n);
	}
	if (material.uvOffset.z > 0.5 && frame.pass.x < 0.5 && frame.grid.x > 0.0) {
		color.rgb = addGrid(color.rgb, n);
	}
	int flags = int(v_state.a * 255.0 + 0.5);
	if ((flags & 8) != 0) {
		color.rgb = mix(color.rgb, frame.instance.rgb, frame.instance.a);
	}
	if ((flags & 4) != 0) {
		color.rgb = mix(color.rgb, frame.invalid.rgb, frame.invalid.a);
	}
	// Particles stay untinted when selected, as vt::map::ShadeFragment leaves them.
	if ((flags & 2) != 0 && material.extra.w < 0.5) {
		color.rgb = mix(color.rgb, frame.selection.rgb, frame.mode.y);
	}
	// The HDR lighting preview's sky (its 2D sky and the 3D skybox) and unlit faces, marked for its
	// auto exposure to leave out: vt::map::UNMEASURED_ALPHA.
	if (mode == MODE_LIGHTING && frame.lighting.w > 1.5 && material.options.y < 0.5 && (frame.pass.x > 0.5 || skyFace || kind > 2.5)) {
		color.a = 254.0 / 255.0;
	}
	if (material.options.y > 2.5) {
		// DecalModulate: the factor its blend (DstColor, SrcColor) doubles and multiplies what is
		// behind by, eased toward grey (no change) by the alpha; as vt::map's raster.
		color.rgb = mix(vec3(0.5), clamp(color.rgb, 0.0, 1.0), clamp(color.a, 0.0, 1.0));
		color.a = 1.0;
	}
	fragColor = color;
}
