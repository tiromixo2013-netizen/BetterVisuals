// Arm ASR GLES 3.2 fullscreen triangle vertex shader.
// Adapted from Arm ASR upstream ffxm_fsr2_vs.glsl.
// Copyright (c) 2023 Advanced Micro Devices, Inc.
// Copyright (c) 2024-2025 Arm Limited.
//
// SPDX-License-Identifier: MIT

#version 320 es

precision highp float;
precision highp int;

void main() {
    // GLES exposes gl_VertexID (the Vulkan GLSL source uses gl_VertexIndex).
    // Three vertices form a fullscreen triangle without a vertex buffer.
    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    vec2 position = corner * 4.0 - 1.0;
    gl_Position = vec4(position, 0.0, 1.0);
}
