#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D color_buffer;
layout(r8, set = 0, binding = 1) uniform restrict writeonly image2D reactive_mask;

// AMD recommends not going above this, as values close to 1.0 are unlikely to ever produce good results.
#define MAX_REACTIVE 0.9

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pos, imageSize(reactive_mask)))) {
		return;
	}

	// Alpha is cleared to 0.0 and holds how much of the pixel was covered by alpha-blended objects.
	float alpha = texelFetch(color_buffer, pos, 0).a;
	imageStore(reactive_mask, pos, vec4(clamp(alpha, 0.0, MAX_REACTIVE), 0.0, 0.0, 0.0));
}
