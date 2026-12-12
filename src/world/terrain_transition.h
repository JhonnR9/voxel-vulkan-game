#ifndef TERRAIN_TRANSITION_H
#define TERRAIN_TRANSITION_H
#include "surface_vegetation.h"
#include <algorithm>
#include <cmath>

namespace voxel {
inline float transition_smooth(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

inline float transition_smoother(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

inline float transition_bias_s(float t, float sharpness) {
	t = std::clamp(t, 0.0f, 1.0f);
	sharpness = std::clamp(sharpness, 0.25f, 4.0f);
	if (std::abs(sharpness - 1.0f) < 1e-4f) return t;
	if (t < 0.5f) return 0.5f * std::pow(2.0f * t, sharpness);
	return 1.0f - 0.5f * std::pow(2.0f * (1.0f - t), sharpness);
}

// Evaluates a configurable pairwise biome transition curve in [0, 1].
// curve_type matches vox::TransitionCurve:
// 0=LINEAR, 1=SMOOTHSTEP, 2=SMOOTHERSTEP, 3=SHARP, 4=EASE_IN, 5=EASE_OUT, 6=STEPPED
inline float eval_transition_curve(float t, int curve_type, float sharpness = 1.0f, int terrace_steps = 4) {
	t = std::clamp(t, 0.0f, 1.0f);
	sharpness = std::clamp(sharpness, 0.25f, 4.0f);
	switch (curve_type) {
		case 0: // LINEAR
			return transition_bias_s(t, sharpness);
		case 1: // SMOOTHSTEP
			return transition_smooth(transition_bias_s(t, sharpness));
		case 2: // SMOOTHERSTEP
			return transition_smoother(transition_bias_s(t, sharpness));
		case 3: // SHARP
			return transition_smooth(transition_bias_s(t, std::clamp(sharpness * 2.6f, 1.5f, 6.0f)));
		case 4: // EASE_IN
			return std::pow(t, std::clamp(1.65f * sharpness, 0.45f, 6.0f));
		case 5: // EASE_OUT
			return 1.0f - std::pow(1.0f - t, std::clamp(1.65f * sharpness, 0.45f, 6.0f));
		case 6: { // STEPPED
			const float steps = float(std::clamp(terrace_steps, 2, 12));
			const float scaled = t * steps;
			const float idx = std::floor(scaled);
			const float frac = scaled - idx;
			const float riser = transition_smooth(transition_bias_s(frac, std::clamp(sharpness * 2.4f, 1.4f, 6.0f)));
			return std::clamp((idx + riser) / steps, 0.0f, 1.0f);
		}
		default:
			return transition_smoother(t);
	}
}

// Smooth bell curve peaking at 1.0 at blend=0.5 and vanishing with 0 slope at 0 and 1.
inline float transition_bump(float blend) {
	blend = std::clamp(blend, 0.0f, 1.0f);
	const float b = 4.0f * blend * (1.0f - blend);
	return b * b;
}

// Small coherent patches mix palettes without a per-block checkerboard.
// World coordinates keep the pattern continuous across chunk boundaries.
inline float transition_patch_scaled(int64_t seed, int32_t x, int32_t z, double size) {
	size = std::clamp(size, 2.0, 64.0);
	const int32_t px = int32_t(std::floor(x / size)), pz = int32_t(std::floor(z / size));
	const float tx = transition_smooth(float(x / size - px));
	const float tz = transition_smooth(float(z / size - pz));
	auto value = [&](int32_t a, int32_t b) {
		return float(vegetation_hash(seed ^ 0x6B31, a, b) >> 40) / 16777215.0f;
	};
	const float a = value(px, pz) * (1 - tx) + value(px + 1, pz) * tx;
	const float b = value(px, pz + 1) * (1 - tx) + value(px + 1, pz + 1) * tx;
	return a * (1 - tz) + b * tz;
}

inline float transition_patch(int64_t seed, int32_t x, int32_t z) {
	return transition_patch_scaled(seed, x, z, 8.0);
}

// Dry coasts keep a shallow sandy shelf, then join the same ocean floor.
inline float coast_height(float wet, float dry, float dryness, float ocean) {
	const float shelf = dryness * (1 - transition_smooth((ocean - 0.45f) / 0.45f));
	return wet + (dry - wet) * shelf;
}

inline float freezing_weight(float climate, float boundary, float width) {
	return 1.0f - transition_smooth((climate - boundary + width) / (2.0f * width));
}

// The ice grows upward from the bed. Melting lowers its top into terraces,
// leaving water above it instead of a hollow cap or a full-height wall.
inline int freezing_height(float weight, float patch, int bed, int water_level) {
	const int depth = std::max(0, water_level - bed - 1);
	const float rise = transition_smooth((weight - 0.10f + (patch - 0.5f) * 0.20f) / 0.80f);
	return bed + int(std::round(depth * rise));
}

} // namespace voxel
#endif
