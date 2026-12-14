#version 300 es
precision highp float;

in vec2 vTexCoord;
layout(location = 0) out vec4 outColor;

uniform sampler2D uAiLuma;          // DSP-produced, output-resolution Y
uniform sampler2D uCurrentChroma;   // current-frame UV, source resolution
uniform sampler2D uPreviousLuma;    // previous DSP output, output resolution
uniform sampler2D uMotion;          // current -> previous UV displacement
uniform sampler2D uMotionConfidence;

uniform bool uHistoryValid;
uniform bool uMotionValid;
uniform float uHistoryWeight;       // clamped to a conservative maximum
uniform float uLumaRejectThreshold; // normalized Y difference

void main() {
    float currentY = texture(uAiLuma, vTexCoord).r;

    // Never sample temporal history unless both the history and motion field
    // have been validated by the host-side renderer.
    float outputY = currentY;
    if (uHistoryValid && uMotionValid) {
        vec4 motionSample = texture(uMotion, vTexCoord);
        vec2 previousUV = vTexCoord - motionSample.xy;
        float inside = step(0.0, previousUV.x) * step(previousUV.x, 1.0)
                     * step(0.0, previousUV.y) * step(previousUV.y, 1.0);

        float confidence = texture(uMotionConfidence, vTexCoord).r * inside;
        float previousY = texture(uPreviousLuma, clamp(previousUV, 0.0, 1.0)).r;
        float disagreement = abs(currentY - previousY);
        float rejectHistory = 1.0 - step(uLumaRejectThreshold, disagreement);
        float historyWeight = clamp(uHistoryWeight, 0.0, 0.15)
                            * confidence * rejectHistory;

        outputY = mix(currentY, previousY, historyWeight);
    }

    // UV is sampled independently; DSP only reconstructs the luma channel.
    vec2 chroma = texture(uCurrentChroma, vTexCoord).rg - vec2(0.5);
    float U = chroma.r;
    float V = chroma.g;

    // BT.709 Y'CbCr -> R'G'B'. Range/transfer handling must match the
    // actual capture format before this pass is enabled in the game.
    vec3 rgb = vec3(
        outputY + 1.5748 * V,
        outputY - 0.1873 * U - 0.4681 * V,
        outputY + 1.8556 * U
    );

    outColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
