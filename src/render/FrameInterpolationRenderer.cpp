#include "FrameInterpolationRenderer.hpp"
#include "Gl.hpp"

#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

using namespace geode::prelude;

namespace {

    constexpr char kVertex[] = R"glsl(
attribute vec2 a_position;
attribute vec2 a_texCoord;
varying vec2 v_uv;
void main() {
    v_uv = a_texCoord;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)glsl";

    // Pass 1: coarse block motion with conditional diagonal probes for fast movement.
    constexpr char kMotionFragment[] = R"glsl(
precision highp float;
varying vec2 v_uv;
uniform sampler2D u_previous;
uniform sampler2D u_current;
uniform sampler2D u_reusedMotion;
uniform sampler2D u_gameMotion;
uniform sampler2D u_hardwareMotion;
uniform vec2 u_invResolution;
uniform vec2 u_motionGridSize;
uniform float u_hasReuse;
uniform float u_hasGameMotion;
uniform float u_hasHardwareMotion;

float matchCost(vec4 a, vec4 b) {
    float alphaCost = abs(a.a - b.a);
    float colorCost = 0.0;
    if (a.a > 0.02 && b.a > 0.02) {
        vec3 d = abs(a.rgb - b.rgb);
        colorCost = max(d.r, max(d.g, d.b));
    }
    return max(colorCost, alphaCost * 0.85);
}

void main() {
    vec2 blockIndex = floor(v_uv * u_motionGridSize);
    vec2 blockUv = clamp((blockIndex * 16.0 + vec2(8.0)) * u_invResolution,
        0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec2 searchStep = 16.0 * u_invResolution;
    vec2 baseStep = 8.0 * u_invResolution;
    vec4 current = texture2D(u_current, blockUv);
    float best = 1.0;
    float second = 1.0;
    vec2 bestOffset = vec2(0.0);

    vec4 reused = texture2D(u_reusedMotion, blockUv);
    vec2 reusedOffset = (reused.rg * 2.0 - 1.0) * searchStep;
    float reusedCost = matchCost(current, texture2D(
        u_previous, clamp(blockUv + reusedOffset, 0.0, 1.0)));
    bool reuseValid = u_hasReuse > 0.5 && reused.a > 0.45 && reusedCost < 0.065;

    // Prefer the game's own per-sprite motion when it agrees with the captured
    // colour pair. The sidecar stores current-minus-previous NDC, so negate and
    // convert to texture UV displacement to sample the previous frame.
    vec4 gameMotion = texture2D(u_gameMotion, blockUv);
    vec2 gameOffset = -gameMotion.rg * 0.5;
    bool gameInRange = abs(gameOffset.x) <= searchStep.x && abs(gameOffset.y) <= searchStep.y;
    float gameCost = matchCost(current, texture2D(
        u_previous, clamp(blockUv + gameOffset, 0.0, 1.0)));
    bool gameValid = u_hasGameMotion > 0.5 && gameMotion.a > 0.5 &&
        gameInRange && gameCost < 0.12;

    // QCOM returns reference-to-target vectors in input-frame pixels.
    // Convert to current-to-previous UV and validate against the actual pair.
    vec2 hardwarePixels = texture2D(u_hardwareMotion, blockUv).rg;
    // Both captured frames and reconstruction are native resolution;
    // QCOM source-pixel vectors therefore use the full inverse resolution.
    vec2 hardwareOffset = -hardwarePixels * u_invResolution;
    bool hardwareInRange = abs(hardwareOffset.x) <= searchStep.x &&
        abs(hardwareOffset.y) <= searchStep.y;
    float hardwareCost = matchCost(current, texture2D(
        u_previous, clamp(blockUv + hardwareOffset, 0.0, 1.0)));
    bool hardwareValid = u_hasHardwareMotion > 0.5 && hardwareInRange &&
        hardwareCost < 0.12;

    float c = 0.0;
    if (gameValid) {
        best = gameCost;
        bestOffset = gameOffset;
        second = gameCost + 0.02;
    }
    else if (hardwareValid) {
        best = hardwareCost;
        bestOffset = hardwareOffset;
        second = hardwareCost + 0.02;
    }
    else if (reuseValid) {
        best = reusedCost;
        bestOffset = reusedOffset;
        second = reusedCost + 0.02;
    } else {
        best = matchCost(current, texture2D(u_previous, blockUv));
        second = 1.0;
        c = matchCost(current,
            texture2D(u_previous,
            clamp(blockUv + vec2(-baseStep.x, 0.0), 0.0, 1.0)));
        if (c < best) { second = best; best = c; bestOffset = vec2(-baseStep.x, 0.0); }
        else { second = min(second, c); }
        c = matchCost(current, texture2D(u_previous,
            clamp(blockUv + vec2(baseStep.x, 0.0), 0.0, 1.0)));
        if (c < best) { second = best; best = c; bestOffset = vec2(baseStep.x, 0.0); }
        else { second = min(second, c); }
        c = matchCost(current, texture2D(u_previous,
            clamp(blockUv + vec2(0.0, -baseStep.y), 0.0, 1.0)));
        if (c < best) { second = best; best = c; bestOffset = vec2(0.0, -baseStep.y); }
        else { second = min(second, c); }
        c = matchCost(current, texture2D(u_previous,
            clamp(blockUv + vec2(0.0, baseStep.y), 0.0, 1.0)));
        if (c < best) { second = best; best = c; bestOffset = vec2(0.0, baseStep.y); }
        else { second = min(second, c); }

        // Extra diagonal taps only when the ordinary search is inconclusive.
        if (best > 0.055) {
            c = matchCost(current, texture2D(u_previous,
                clamp(blockUv + vec2(-baseStep.x, -baseStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(-baseStep.x, -baseStep.y); }
            else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous,
                clamp(blockUv + vec2(baseStep.x, -baseStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(baseStep.x, -baseStep.y); }
            else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous,
                clamp(blockUv + vec2(-baseStep.x, baseStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(-baseStep.x, baseStep.y); }
            else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous,
                clamp(blockUv + vec2(baseStep.x, baseStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(baseStep.x, baseStep.y); }
            else { second = min(second, c); }
        }
    }

        // Adaptive outer ring: only ambiguous blocks pay for probes up to 16 source pixels.
        if (best > 0.055) {
            vec2 outerStep = searchStep;
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(-outerStep.x, 0.0), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(-outerStep.x, 0.0); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(outerStep.x, 0.0), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(outerStep.x, 0.0); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(0.0, -outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(0.0, -outerStep.y); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(0.0, outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(0.0, outerStep.y); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(-outerStep.x, -outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(-outerStep.x, -outerStep.y); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(outerStep.x, -outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(outerStep.x, -outerStep.y); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(-outerStep.x, outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(-outerStep.x, outerStep.y); } else { second = min(second, c); }
            c = matchCost(current, texture2D(u_previous, clamp(blockUv + vec2(outerStep.x, outerStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; bestOffset = vec2(outerStep.x, outerStep.y); } else { second = min(second, c); }
        }
    // Trusted game, QCOM, and reused vectors are already checked against the
    // real color pair above. Their reverse direction is known by sign, so skip
    // the second block-search pass and preserve the real-frame deadline.
    float reverseBest = best;
    vec2 reverseOffset = -bestOffset;
    if (!gameValid && !hardwareValid && !reuseValid) {
        vec2 previousUv = clamp(blockUv + bestOffset, 0.0, 1.0);
            vec4 previous = texture2D(u_previous, previousUv);
            reverseBest = matchCost(previous, texture2D(u_current, previousUv));
            reverseOffset = vec2(0.0);
        c = matchCost(previous,
            texture2D(u_current,
            clamp(previousUv - vec2(baseStep.x, 0.0), 0.0, 1.0)));
        if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-baseStep.x, 0.0); }
        c = matchCost(previous, texture2D(u_current,
            clamp(previousUv + vec2(baseStep.x, 0.0), 0.0, 1.0)));
        if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(baseStep.x, 0.0); }
        c = matchCost(previous, texture2D(u_current,
            clamp(previousUv - vec2(0.0, baseStep.y), 0.0, 1.0)));
        if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(0.0, -baseStep.y); }
        c = matchCost(previous, texture2D(u_current,
            clamp(previousUv + vec2(0.0, baseStep.y), 0.0, 1.0)));
        if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(0.0, baseStep.y); }

        if (reverseBest > 0.055) {
            c = matchCost(previous, texture2D(u_current,
                clamp(previousUv + vec2(-baseStep.x, -baseStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-baseStep.x, -baseStep.y); }
            c = matchCost(previous, texture2D(u_current,
                clamp(previousUv + vec2(baseStep.x, -baseStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(baseStep.x, -baseStep.y); }
            c = matchCost(previous, texture2D(u_current,
                clamp(previousUv + vec2(-baseStep.x, baseStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-baseStep.x, baseStep.y); }
            c = matchCost(previous, texture2D(u_current,
                clamp(previousUv + vec2(baseStep.x, baseStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(baseStep.x, baseStep.y); }
        }

        if (reverseBest > 0.055) {
            vec2 outerStep = searchStep;
            c = matchCost(previous, texture2D(u_current, clamp(previousUv - vec2(outerStep.x, 0.0), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-outerStep.x, 0.0); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(outerStep.x, 0.0), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(outerStep.x, 0.0); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv - vec2(0.0, outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(0.0, -outerStep.y); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(0.0, outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(0.0, outerStep.y); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(-outerStep.x, -outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-outerStep.x, -outerStep.y); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(outerStep.x, -outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(outerStep.x, -outerStep.y); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(-outerStep.x, outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(-outerStep.x, outerStep.y); }
            c = matchCost(previous, texture2D(u_current, clamp(previousUv + vec2(outerStep.x, outerStep.y), 0.0, 1.0)));
            if (c < reverseBest) { reverseBest = c; reverseOffset = vec2(outerStep.x, outerStep.y); }
        }

    }
    bool inconsistent =
        abs(reverseOffset.x + bestOffset.x) > baseStep.x * 0.55 ||
        abs(reverseOffset.y + bestOffset.y) > baseStep.y * 0.55;
    float confidence = clamp((second - best) * 12.0, 0.0, 1.0) *
        clamp((0.12 - best) * 9.0, 0.0, 1.0);
    if (gameValid) confidence = min(gameMotion.a, clamp((0.12 - best) * 9.0, 0.0, 1.0));
    else if (hardwareValid) confidence = clamp((0.12 - best) * 9.0, 0.0, 1.0);
    else if (reuseValid) confidence = min(reused.a, clamp((0.065 - best) * 16.0, 0.0, 1.0));
    else if (u_hasReuse > 0.5 && reused.a < 0.65 && confidence > reused.a)
        confidence = mix(reused.a, confidence, 0.35);
    if (best > 0.105 || reverseBest > 0.105 || inconsistent) confidence = 0.0;
    bool directionReversal = !gameValid && !hardwareValid && u_hasReuse > 0.5 && reused.a > 0.45 &&
        !reuseValid && dot(bestOffset, reusedOffset) < -0.000001;
    if (directionReversal) confidence = 0.0;
    vec2 encodedOffset = clamp(bestOffset / max(searchStep, vec2(0.000001)),
        -1.0, 1.0) * 0.5 + 0.5;
    gl_FragColor = vec4(encodedOffset, clamp(best, 0.0, 1.0), confidence);
}
)glsl";

    // Pass 2: alpha-aware reconstruction; fast motion uses a conservative 0.25 step.
    constexpr char kFragment[] = R"glsl(
precision highp float;
varying vec2 v_uv;
uniform sampler2D u_previous;
uniform sampler2D u_current;
uniform sampler2D u_motion;
uniform vec2 u_invResolution;
uniform vec2 u_motionTexel;
uniform float u_predictionFraction;

float matchCost(vec4 a, vec4 b) {
    float alphaCost = abs(a.a - b.a);
    float colorCost = 0.0;
    if (a.a > 0.02 && b.a > 0.02) {
        vec3 d = abs(a.rgb - b.rgb);
        colorCost = max(d.r, max(d.g, d.b));
    }
    return max(colorCost, alphaCost * 0.85);
}

void main() {
    vec4 currentSample = texture2D(u_current, v_uv);
    vec2 outputPixel = floor(v_uv / u_invResolution);
    vec2 coarseBlockIndex = floor(outputPixel / 16.0);
    vec2 coarseBlockUv = clamp((coarseBlockIndex * 16.0 + vec2(8.0)) * u_invResolution,
        0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec2 refineBlockIndex = floor(outputPixel / 8.0);
    vec2 refineUv = clamp((refineBlockIndex * 8.0 + vec2(4.0)) * u_invResolution,
        0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);

    vec4 motion = texture2D(u_motion, coarseBlockUv);
    vec2 searchStep = 16.0 * u_invResolution;
    vec2 offset = (motion.rg * 2.0 - 1.0) * searchStep;
    vec2 motionLeft = (texture2D(u_motion, coarseBlockUv - vec2(u_motionTexel.x, 0.0)).rg * 2.0 - 1.0) * searchStep;
    vec2 motionRight = (texture2D(u_motion, coarseBlockUv + vec2(u_motionTexel.x, 0.0)).rg * 2.0 - 1.0) * searchStep;
    vec2 motionUp = (texture2D(u_motion, coarseBlockUv - vec2(0.0, u_motionTexel.y)).rg * 2.0 - 1.0) * searchStep;
    vec2 motionDown = (texture2D(u_motion, coarseBlockUv + vec2(0.0, u_motionTexel.y)).rg * 2.0 - 1.0) * searchStep;
    float disagreement = max(
        max(length(motionLeft - offset), length(motionRight - offset)),
        max(length(motionUp - offset), length(motionDown - offset))
    ) / max(length(searchStep), 0.000001);

    bool protectedPrediction = motion.a < 0.55 || disagreement > 0.55;
    if (!protectedPrediction) {
        vec4 edgeCenter = texture2D(u_current, refineUv);
        vec4 left = texture2D(u_current, clamp(refineUv - searchStep, 0.0, 1.0));
        vec4 right = texture2D(u_current, clamp(refineUv + searchStep, 0.0, 1.0));
        vec4 up = texture2D(u_current, clamp(refineUv - vec2(0.0, searchStep.y), 0.0, 1.0));
        vec4 down = texture2D(u_current, clamp(refineUv + vec2(0.0, searchStep.y), 0.0, 1.0));
        float edgeComplexity = max(
            matchCost(left, edgeCenter) + matchCost(right, edgeCenter),
            matchCost(up, edgeCenter) + matchCost(down, edgeCenter));
        protectedPrediction = edgeComplexity > 0.075;
    }

    float confidence = motion.a;
    if (protectedPrediction) {
        vec4 refineCurrentSample = texture2D(u_current, refineUv);
        vec2 halfStep = searchStep * 0.5;
        float best = 1.0;
        float second = 1.0;
        vec2 refinedOffset = offset;
        float c = matchCost(refineCurrentSample, texture2D(u_previous,
            clamp(refineUv + offset, 0.0, 1.0)));
        best = c;
        c = matchCost(refineCurrentSample, texture2D(u_previous,
            clamp(refineUv + offset + vec2(-halfStep.x, 0.0), 0.0, 1.0)));
        if (c < best) { second = best; best = c; refinedOffset = offset + vec2(-halfStep.x, 0.0); }
        else { second = min(second, c); }
        c = matchCost(refineCurrentSample, texture2D(u_previous,
            clamp(refineUv + offset + vec2(halfStep.x, 0.0), 0.0, 1.0)));
        if (c < best) { second = best; best = c; refinedOffset = offset + vec2(halfStep.x, 0.0); }
        else { second = min(second, c); }
        c = matchCost(refineCurrentSample, texture2D(u_previous,
            clamp(refineUv + offset + vec2(0.0, -halfStep.y), 0.0, 1.0)));
        if (c < best) { second = best; best = c; refinedOffset = offset + vec2(0.0, -halfStep.y); }
        else { second = min(second, c); }
        c = matchCost(refineCurrentSample, texture2D(u_previous,
            clamp(refineUv + offset + vec2(0.0, halfStep.y), 0.0, 1.0)));
        if (c < best) { second = best; best = c; refinedOffset = offset + vec2(0.0, halfStep.y); }
        else { second = min(second, c); }
        if (best > 0.045) {
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + offset + vec2(-halfStep.x, -halfStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset = offset + vec2(-halfStep.x, -halfStep.y); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + offset + vec2(halfStep.x, -halfStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset = offset + vec2(halfStep.x, -halfStep.y); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + offset + vec2(-halfStep.x, halfStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset = offset + vec2(-halfStep.x, halfStep.y); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + offset + vec2(halfStep.x, halfStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset = offset + vec2(halfStep.x, halfStep.y); }
            else { second = min(second, c); }
        }
        // A final one-output-pixel probe is only paid by uncertain blocks.
        // This recovers odd-pixel motion without increasing the common stable path cost.
        if (best > 0.015) {
            vec2 fineStep = searchStep * 0.25;
            vec2 fineBase = refinedOffset;
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + fineBase + vec2(-fineStep.x, 0.0), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset += vec2(-fineStep.x, 0.0); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + fineBase + vec2(fineStep.x, 0.0), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset += vec2(fineStep.x, 0.0); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + fineBase + vec2(0.0, -fineStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset += vec2(0.0, -fineStep.y); }
            else { second = min(second, c); }
            c = matchCost(refineCurrentSample, texture2D(u_previous,
                clamp(refineUv + fineBase + vec2(0.0, fineStep.y), 0.0, 1.0)));
            if (c < best) { second = best; best = c; refinedOffset += vec2(0.0, fineStep.y); }
            else { second = min(second, c); }
            if (best > 0.025) {
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + fineBase + vec2(-fineStep.x, -fineStep.y), 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset += vec2(-fineStep.x, -fineStep.y); }
                else { second = min(second, c); }
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + fineBase + vec2(fineStep.x, -fineStep.y), 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset += vec2(fineStep.x, -fineStep.y); }
                else { second = min(second, c); }
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + fineBase + vec2(-fineStep.x, fineStep.y), 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset += vec2(-fineStep.x, fineStep.y); }
                else { second = min(second, c); }
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + fineBase + vec2(fineStep.x, fineStep.y), 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset += vec2(fineStep.x, fineStep.y); }
                else { second = min(second, c); }
            }

            // GLES FG 2.0: uncertain blocks receive a final half-pixel
            // refinement. All probes are measured around the same base offset
            // so a successful tap cannot bias the remaining search directions.
            if (best > 0.012 && best < 0.105) {
                vec2 subpixelBase = refinedOffset;
                vec2 subpixelStep = fineStep * 0.5;
                vec2 candidateOffset = subpixelBase + vec2(-subpixelStep.x, 0.0);
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + candidateOffset, 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset = candidateOffset; }
                else { second = min(second, c); }

                candidateOffset = subpixelBase + vec2(subpixelStep.x, 0.0);
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + candidateOffset, 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset = candidateOffset; }
                else { second = min(second, c); }

                candidateOffset = subpixelBase + vec2(0.0, -subpixelStep.y);
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + candidateOffset, 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset = candidateOffset; }
                else { second = min(second, c); }

                candidateOffset = subpixelBase + vec2(0.0, subpixelStep.y);
                c = matchCost(refineCurrentSample, texture2D(u_previous,
                    clamp(refineUv + candidateOffset, 0.0, 1.0)));
                if (c < best) { second = best; best = c; refinedOffset = candidateOffset; }
                else { second = min(second, c); }
            }
        }
        confidence = clamp((second - best) * 10.0, 0.0, 1.0);
        if (best > 0.105) confidence = 0.0;
        offset = refinedOffset;
    }

    if (confidence < 0.30 || (disagreement > 1.15 && !protectedPrediction)) {
        vec4 previousSample = texture2D(u_previous, v_uv);
        float previousLuma = dot(previousSample.rgb, vec3(0.299, 0.587, 0.114));
        float currentLuma = dot(currentSample.rgb, vec3(0.299, 0.587, 0.114));
        vec3 previousChroma = previousSample.rgb / max(previousLuma, 0.025);
        vec3 currentChroma = currentSample.rgb / max(currentLuma, 0.025);
        vec3 chromaDelta = abs(previousChroma - currentChroma);
        float chromaCost = max(chromaDelta.r, max(chromaDelta.g, chromaDelta.b));
        float lumaDelta = abs(currentLuma - previousLuma);
        float alphaDelta = abs(currentSample.a - previousSample.a);
        bool fadeFromBlack = min(previousLuma, currentLuma) < 0.025 &&
            max(previousLuma, currentLuma) < 0.42 && chromaCost < 0.65;
        bool photometricTransition = (chromaCost < 0.20 || fadeFromBlack) &&
            lumaDelta > 0.008 && lumaDelta < 0.42;
        vec3 alphaRgbDelta = abs(previousSample.rgb - currentSample.rgb);
        float alphaRgbCost = max(alphaRgbDelta.r, max(alphaRgbDelta.g, alphaRgbDelta.b));
        bool alphaTransition = alphaDelta > 0.02 && alphaRgbCost < 0.05;
        if (photometricTransition || alphaTransition)
            gl_FragColor = mix(previousSample, currentSample, clamp(u_predictionFraction, 0.0, 1.0));
        else
            gl_FragColor = currentSample;
        return;
    }

    float motionMagnitude = length(offset) / max(length(searchStep), 0.000001);
    float requestedFraction = clamp(u_predictionFraction, 0.05, 0.95);
    float predictionFraction = (motionMagnitude > 0.72 || confidence < 0.55)
        ? min(1.0 - requestedFraction, 0.25) : (1.0 - requestedFraction);
    vec2 predictedCoord = clamp(v_uv - offset * predictionFraction, 0.0, 1.0);
    gl_FragColor = texture2D(u_current, predictedCoord);
}
)glsl";

    constexpr char kPresentFragment[] = R"glsl(
varying vec2 v_uv;
uniform sampler2D u_texture;
void main() { gl_FragColor = texture2D(u_texture, v_uv); }
)glsl";

    bv::render::VertexAttributeState captureFramePassAttribute(GLuint index) {
        bv::render::VertexAttributeState state;
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &state.enabled);
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &state.buffer);
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_SIZE, &state.size);
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &state.stride);
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_TYPE, &state.type);
        glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &state.normalized);
        glGetVertexAttribPointerv(index, GL_VERTEX_ATTRIB_ARRAY_POINTER, &state.pointer);
        return state;
    }

    void restoreFramePassAttribute(GLuint index, bv::render::VertexAttributeState const& state) {
        glBindBuffer(GL_ARRAY_BUFFER, state.buffer);
        glVertexAttribPointer(
            index, state.size, state.type, static_cast<GLboolean>(state.normalized),
            state.stride, state.pointer
        );
        if (state.enabled == GL_TRUE) glEnableVertexAttribArray(index);
        else glDisableVertexAttribArray(index);
    }

    void restoreCapability(GLenum capability, GLboolean enabled) {
        if (enabled == GL_TRUE) glEnable(capability);
        else glDisable(capability);
    }

    class FramePassStateGuard final {
    public:
        FramePassStateGuard() {
            glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &m_activeTexture);
            for (GLint unit = 0; unit < 3; ++unit) {
                glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_textures[unit]);
            }
            glActiveTexture(static_cast<GLenum>(m_activeTexture));
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_arrayBuffer);
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_framebuffer);
            glGetIntegerv(GL_VIEWPORT, m_viewport);
            glGetBooleanv(GL_COLOR_WRITEMASK, m_colorMask);
            m_blend = glIsEnabled(GL_BLEND);
            m_depthTest = glIsEnabled(GL_DEPTH_TEST);
            m_stencilTest = glIsEnabled(GL_STENCIL_TEST);
            m_scissorTest = glIsEnabled(GL_SCISSOR_TEST);
            m_cullFace = glIsEnabled(GL_CULL_FACE);
            m_attributes[0] = captureFramePassAttribute(bv::render::FullscreenQuad::kPositionAttribute);
            m_attributes[1] = captureFramePassAttribute(bv::render::FullscreenQuad::kTexCoordAttribute);
        }

        ~FramePassStateGuard() {
            restoreFramePassAttribute(bv::render::FullscreenQuad::kPositionAttribute, m_attributes[0]);
            restoreFramePassAttribute(bv::render::FullscreenQuad::kTexCoordAttribute, m_attributes[1]);
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_arrayBuffer));
            for (GLint unit = 0; unit < 3; ++unit) {
                glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_textures[unit]));
            }
            glActiveTexture(static_cast<GLenum>(m_activeTexture));
            glUseProgram(static_cast<GLuint>(m_program));
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m_framebuffer));
            glViewport(m_viewport[0], m_viewport[1], m_viewport[2], m_viewport[3]);
            glColorMask(m_colorMask[0], m_colorMask[1], m_colorMask[2], m_colorMask[3]);
            restoreCapability(GL_BLEND, m_blend);
            restoreCapability(GL_DEPTH_TEST, m_depthTest);
            restoreCapability(GL_STENCIL_TEST, m_stencilTest);
            restoreCapability(GL_SCISSOR_TEST, m_scissorTest);
            restoreCapability(GL_CULL_FACE, m_cullFace);
        }

        FramePassStateGuard(FramePassStateGuard const&) = delete;
        FramePassStateGuard& operator=(FramePassStateGuard const&) = delete;

    private:
        GLint m_program = 0;
        GLint m_activeTexture = GL_TEXTURE0;
        GLint m_textures[3] = {};
        GLint m_arrayBuffer = 0;
        GLint m_framebuffer = 0;
        GLint m_viewport[4] = {};
        GLboolean m_colorMask[4] = {};
        GLboolean m_blend = GL_FALSE;
        GLboolean m_depthTest = GL_FALSE;
        GLboolean m_stencilTest = GL_FALSE;
        GLboolean m_scissorTest = GL_FALSE;
        GLboolean m_cullFace = GL_FALSE;
        std::array<bv::render::VertexAttributeState, 2> m_attributes = {};
    };
} // namespace

namespace bv::render {

    bool FrameInterpolationRenderer::prepare(GLsizei width, GLsizei height) {
        if (width <= 0 || height <= 0) return false;
        if (width == m_surfaceWidth && height == m_surfaceHeight &&
            m_motionProgram && m_program && m_presentProgram && m_outputTexture &&
            m_framebuffer && m_motionTextures[0] && m_motionTextures[1] &&
            m_motionFramebuffers[0] && m_motionFramebuffers[1]) {
            return true;
        }
        GlStateGuard state;

        if (!m_motionProgram) {
            std::array<std::string_view, 1> vertexSources{kVertex};
            std::array<std::string_view, 1> motionSources{kMotionFragment};
            m_motionProgram = compileShaderProgram(
                "Android adaptive block motion estimation", vertexSources, motionSources
            );
            std::array<std::string_view, 1> fragmentSources{kFragment};
            m_program = compileShaderProgram(
                "Android predictive frame reconstruction", vertexSources, fragmentSources
            );
            std::array<std::string_view, 1> presentSources{kPresentFragment};
            m_presentProgram = compileShaderProgram(
                "Android generated-frame presentation", vertexSources, presentSources
            );
            if (!m_motionProgram || !m_program || !m_presentProgram) {
                destroyResources();
                return false;
            }

            m_motionPreviousUniform = glGetUniformLocation(m_motionProgram, "u_previous");
            m_motionCurrentUniform = glGetUniformLocation(m_motionProgram, "u_current");
            m_motionReuseUniform = glGetUniformLocation(m_motionProgram, "u_reusedMotion");
            m_motionInvResolutionUniform = glGetUniformLocation(m_motionProgram, "u_invResolution");
            m_motionGridSizeUniform = glGetUniformLocation(m_motionProgram, "u_motionGridSize");
            m_motionHasReuseUniform = glGetUniformLocation(m_motionProgram, "u_hasReuse");
            m_motionGameUniform = glGetUniformLocation(m_motionProgram, "u_gameMotion");
            m_motionHasGameUniform = glGetUniformLocation(m_motionProgram, "u_hasGameMotion");
            m_motionHardwareUniform = glGetUniformLocation(m_motionProgram, "u_hardwareMotion");
            m_motionHasHardwareUniform = glGetUniformLocation(m_motionProgram, "u_hasHardwareMotion");
            m_previousUniform = glGetUniformLocation(m_program, "u_previous");
            m_currentUniform = glGetUniformLocation(m_program, "u_current");
            m_motionUniform = glGetUniformLocation(m_program, "u_motion");
            m_invResolutionUniform = glGetUniformLocation(m_program, "u_invResolution");
            m_motionTexelUniform = glGetUniformLocation(m_program, "u_motionTexel");
            m_predictionFractionUniform = glGetUniformLocation(m_program, "u_predictionFraction");
            m_presentTextureUniform = glGetUniformLocation(m_presentProgram, "u_texture");

            if (m_motionPreviousUniform < 0 || m_motionCurrentUniform < 0 ||
                m_motionReuseUniform < 0 || m_motionGameUniform < 0 || m_motionHasGameUniform < 0 || m_motionHardwareUniform < 0 || m_motionHasHardwareUniform < 0 || m_motionInvResolutionUniform < 0 ||
                m_motionGridSizeUniform < 0 || m_motionHasReuseUniform < 0 ||
                m_previousUniform < 0 || m_currentUniform < 0 || m_motionUniform < 0 ||
                m_invResolutionUniform < 0 || m_motionTexelUniform < 0 ||
                m_predictionFractionUniform < 0 || m_presentTextureUniform < 0 || !m_quad.initialize("predictive frame generation")) {
                destroyResources();
                return false;
            }
        }

        if (!m_outputTexture) glGenTextures(1, &m_outputTexture);
        if (!m_framebuffer) glGenFramebuffers(1, &m_framebuffer);
        if (!m_motionTextures[0] || !m_motionTextures[1]) {
            glGenTextures(2, m_motionTextures.data());
        }
        if (!m_motionFramebuffers[0] || !m_motionFramebuffers[1]) {
            glGenFramebuffers(2, m_motionFramebuffers.data());
        }
        if (!m_outputTexture || !m_framebuffer || !m_motionTextures[0] ||
            !m_motionTextures[1] || !m_motionFramebuffers[0] || !m_motionFramebuffers[1]) {
            destroyResources();
            return false;
        }

        // GLES FG 3.0 keeps reconstruction at the captured surface's native
        // resolution. Only the motion field is coarse; source/output pixels are
        // never downscaled.
        auto const outputWidth = width;
        auto const outputHeight = height;
        auto const motionWidth = std::max<GLsizei>(1, (width + 15) / 16);
        auto const motionHeight = std::max<GLsizei>(1, (height + 15) / 16);

        glBindTexture(GL_TEXTURE_2D, m_outputTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, outputWidth, outputHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_outputTexture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log::error("Predictive frame output framebuffer is incomplete");
            destroyResources();
            return false;
        }

        for (std::size_t i = 0; i < m_motionTextures.size(); ++i) {
            glBindTexture(GL_TEXTURE_2D, m_motionTextures[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, motionWidth, motionHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, m_motionFramebuffers[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_motionTextures[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                log::error("Predictive motion-field framebuffer {} is incomplete", i);
                destroyResources();
                return false;
            }
        }

        m_width = outputWidth;
        m_height = outputHeight;
        m_motionWidth = motionWidth;
        m_motionHeight = motionHeight;
        m_surfaceWidth = width;
        m_surfaceHeight = height;
        m_motionReadIndex = 0;
        m_hasMotionHistory = false;

        glUseProgram(m_motionProgram);
        glUniform1i(m_motionPreviousUniform, 0);
        glUniform1i(m_motionCurrentUniform, 1);
        glUniform1i(m_motionReuseUniform, 2);
        glUniform1i(m_motionGameUniform, 3);
        glUniform1i(m_motionHardwareUniform, 4);
        glUseProgram(m_program);
        glUniform1i(m_previousUniform, 0);
        glUniform1i(m_currentUniform, 1);
        glUniform1i(m_motionUniform, 2);
        glUseProgram(m_presentProgram);
        glUniform1i(m_presentTextureUniform, 0);
        m_qcomMotionEstimator.prepare(width, height); // Optional; software/game vectors remain the fallback.
        return true;
    }

    bool FrameInterpolationRenderer::generate(GLuint previousFrame, GLuint currentFrame, GLfloat factor, GLuint gameMotionTexture) {
        if (!previousFrame || !currentFrame || previousFrame == currentFrame ||
            !m_motionProgram || !m_program || !m_framebuffer || !m_outputTexture ||
            !m_motionTextures[0] || !m_motionTextures[1] ||
            m_width <= 0 || m_height <= 0 || m_motionWidth <= 0 || m_motionHeight <= 0) {
            return false;
        }

        bool const hasHardwareMotion = m_qcomMotionEstimator.estimate(previousFrame, currentFrame);
        GLuint const hardwareMotionTexture = hasHardwareMotion
            ? m_qcomMotionEstimator.motionTexture() : 0;

        FramePassStateGuard state;
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        // Always ping-pong, including the first pass, so the motion texture
        // attached for writing is never simultaneously sampled as reuse history.
        auto const writeIndex = 1 - m_motionReadIndex;

        // Coarse 16x16 motion field with validated temporal vector reuse.
        glBindFramebuffer(GL_FRAMEBUFFER, m_motionFramebuffers[writeIndex]);
        glViewport(0, 0, m_motionWidth, m_motionHeight);
        glUseProgram(m_motionProgram);
        glUniform2f(m_motionInvResolutionUniform, 1.f / m_width, 1.f / m_height);
        glUniform2f(m_motionGridSizeUniform, static_cast<GLfloat>(m_motionWidth), static_cast<GLfloat>(m_motionHeight));
        glUniform1f(m_motionHasReuseUniform, m_hasMotionHistory ? 1.f : 0.f);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, previousFrame);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, currentFrame);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, m_motionTextures[m_motionReadIndex]);
        GLint previousGameMotionBinding = 0;
        glActiveTexture(GL_TEXTURE3);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousGameMotionBinding);
        glBindTexture(GL_TEXTURE_2D, gameMotionTexture ? gameMotionTexture : m_motionTextures[m_motionReadIndex]);
        GLint previousHardwareMotionBinding = 0;
        glActiveTexture(GL_TEXTURE4);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousHardwareMotionBinding);
        glBindTexture(GL_TEXTURE_2D, hardwareMotionTexture ? hardwareMotionTexture : m_motionTextures[m_motionReadIndex]);
        glUseProgram(m_motionProgram);
        glUniform1f(m_motionHasGameUniform, gameMotionTexture ? 1.f : 0.f);
        glUniform1f(m_motionHasHardwareUniform, hardwareMotionTexture ? 1.f : 0.f);
        m_quad.bind();
        FullscreenQuad::draw();
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousGameMotionBinding));
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousHardwareMotionBinding));
        glActiveTexture(GL_TEXTURE2);
        auto const motionPassError = glGetError();
        if (motionPassError != GL_NO_ERROR) {
            log::error("Predictive motion pass failed with GL error 0x{:04x}",
                static_cast<unsigned>(motionPassError));
            return false;
        }

        // Reconstruct at native surface resolution; uncertain regions use the
        // current real frame as a safe fallback instead of inventing pixels.
        glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
        glViewport(0, 0, m_width, m_height);
        glUseProgram(m_program);
        glUniform2f(m_invResolutionUniform, 1.f / m_width, 1.f / m_height);
        glUniform2f(m_motionTexelUniform, 1.f / m_motionWidth, 1.f / m_motionHeight);
        glUniform1f(m_predictionFractionUniform, std::clamp(factor, 0.05f, 0.95f));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, previousFrame);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, currentFrame);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, m_motionTextures[writeIndex]);
        m_quad.bind();
        FullscreenQuad::draw();
        auto const reconstructionError = glGetError();
        if (reconstructionError != GL_NO_ERROR) {
            log::error("Predictive reconstruction pass failed with GL error 0x{:04x}",
                static_cast<unsigned>(reconstructionError));
            return false;
        }

        // The previous history texture is no longer sampled after reconstruction.
        // Invalidate its attachment now, allowing tile-based GPUs to skip an
        // otherwise unnecessary external-memory store of stale motion data.
        if (m_hasMotionHistory) {
            constexpr GLenum colorAttachment = GL_COLOR_ATTACHMENT0;
            glBindFramebuffer(GL_FRAMEBUFFER, m_motionFramebuffers[m_motionReadIndex]);
            bv::render::gl::discardFramebufferAttachment(GL_FRAMEBUFFER, colorAttachment);
        }

        m_motionReadIndex = writeIndex;
        m_hasMotionHistory = true;
        return true;
    }

    bool FrameInterpolationRenderer::present() {
        if (!presentTexture(m_outputTexture)) return false;

        // The reconstructed texture has now been sampled by the display pass
        // and is fully regenerated on the next successful frame. Discard its
        // attachment contents at end-of-life to avoid an unnecessary store.
        FramePassStateGuard state;
        glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
        constexpr GLenum colorAttachment = GL_COLOR_ATTACHMENT0;
        bv::render::gl::discardFramebufferAttachment(GL_FRAMEBUFFER, colorAttachment);
        return true;
    }

    bool FrameInterpolationRenderer::presentTexture(GLuint texture) {
        if (!texture || !m_presentProgram || m_surfaceWidth <= 0 || m_surfaceHeight <= 0) return false;
        if (glIsTexture(texture) != GL_TRUE) {
            log::error("Generated-frame presentation rejected a non-texture input");
            return false;
        }
        FramePassStateGuard state;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log::error("Generated-frame presentation target (default framebuffer) is incomplete");
            return false;
        }
        glViewport(0, 0, m_surfaceWidth, m_surfaceHeight);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glUseProgram(m_presentProgram);
        glUniform1i(m_presentTextureUniform, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        m_quad.bind();
        FullscreenQuad::draw();
        auto const presentationError = glGetError();
        if (presentationError != GL_NO_ERROR) {
            log::error("Generated-frame fullscreen presentation failed with GL error 0x{:04x}",
                static_cast<unsigned>(presentationError));
            return false;
        }
        return true;
    }

    void FrameInterpolationRenderer::reset() {
        destroyResources();
    }

    void FrameInterpolationRenderer::abandonContext() {
        m_motionFramebuffers = {};
        m_motionTextures = {};
        m_framebuffer = 0;
        m_outputTexture = 0;
        m_motionProgram = 0;
        m_program = 0;
        m_presentProgram = 0;
        m_motionPreviousUniform = -1;
        m_motionCurrentUniform = -1;
        m_motionReuseUniform = -1;
        m_motionInvResolutionUniform = -1;
        m_motionGridSizeUniform = -1;
        m_motionHasReuseUniform = -1;
        m_motionGameUniform = -1;
        m_motionHasGameUniform = -1;
        m_motionHardwareUniform = -1;
        m_motionHasHardwareUniform = -1;
        m_previousUniform = -1;
        m_currentUniform = -1;
        m_motionUniform = -1;
        m_invResolutionUniform = -1;
        m_motionTexelUniform = -1;
        m_predictionFractionUniform = -1;
        m_presentTextureUniform = -1;
        m_width = 0;
        m_height = 0;
        m_surfaceWidth = 0;
        m_surfaceHeight = 0;
        m_motionWidth = 0;
        m_motionHeight = 0;
        m_motionReadIndex = 0;
        m_hasMotionHistory = false;
        m_quad.abandonContext();
        m_qcomMotionEstimator.abandonContext();
    }

    void FrameInterpolationRenderer::destroyResources() {
        m_quad.reset();
        m_qcomMotionEstimator.reset();
        if (m_motionFramebuffers[0] || m_motionFramebuffers[1]) {
            glDeleteFramebuffers(static_cast<GLsizei>(m_motionFramebuffers.size()), m_motionFramebuffers.data());
        }
        if (m_motionTextures[0] || m_motionTextures[1]) {
            glDeleteTextures(static_cast<GLsizei>(m_motionTextures.size()), m_motionTextures.data());
        }
        if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
        if (m_outputTexture) glDeleteTextures(1, &m_outputTexture);
        if (m_motionProgram) glDeleteProgram(m_motionProgram);
        if (m_program) glDeleteProgram(m_program);
        if (m_presentProgram) glDeleteProgram(m_presentProgram);
        m_motionFramebuffers = {};
        m_motionTextures = {};
        m_framebuffer = 0;
        m_outputTexture = 0;
        m_motionProgram = 0;
        m_program = 0;
        m_presentProgram = 0;
        m_motionPreviousUniform = -1;
        m_motionCurrentUniform = -1;
        m_motionReuseUniform = -1;
        m_motionInvResolutionUniform = -1;
        m_motionGridSizeUniform = -1;
        m_motionHasReuseUniform = -1;
        m_motionGameUniform = -1;
        m_motionHasGameUniform = -1;
        m_motionHardwareUniform = -1;
        m_motionHasHardwareUniform = -1;
        m_previousUniform = -1;
        m_currentUniform = -1;
        m_motionUniform = -1;
        m_invResolutionUniform = -1;
        m_motionTexelUniform = -1;
        m_predictionFractionUniform = -1;
        m_presentTextureUniform = -1;
        m_width = 0;
        m_height = 0;
        m_surfaceWidth = 0;
        m_surfaceHeight = 0;
        m_motionWidth = 0;
        m_motionHeight = 0;
        m_motionReadIndex = 0;
        m_hasMotionHistory = false;
    }

} // namespace bv::render
