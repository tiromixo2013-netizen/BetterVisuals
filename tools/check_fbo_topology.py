from pathlib import Path

def main() -> None:
    pipeline = Path("src/render/PostProcessPipeline.cpp").read_text(encoding="utf-8")
    pipeline_h = Path("src/render/PostProcessPipeline.hpp").read_text(encoding="utf-8")
    sgsr = Path("src/render/SgsrRenderer.cpp").read_text(encoding="utf-8")
    sgsr_h = Path("src/render/SgsrRenderer.hpp").read_text(encoding="utf-8")
    sgsr2 = Path("src/render/Sgsr2Renderer.cpp").read_text(encoding="utf-8")
    nis = Path("src/render/NISRenderer.cpp").read_text(encoding="utf-8")
    mwsr = Path("src/render/MwsrRenderer.cpp").read_text(encoding="utf-8")
    asr = Path("src/render/ArmAsrGlesRuntime.cpp").read_text(encoding="utf-8")
    main_cpp = Path("src/main.cpp").read_text(encoding="utf-8")
    import json
    settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

    # One shared scene-capture target and at most one shared ping-pong target.
    assert "glGenFramebuffers(1, &m_framebuffers[0])" in pipeline
    assert "glGenFramebuffers(1, &m_framebuffers[1])" in pipeline
    assert "m_needsPingPong && m_framebuffers[1] == 0" in pipeline
    assert "glDeleteFramebuffers(1, &m_framebuffers[1])" in pipeline
    assert "std::array<GLuint, 2> m_framebuffers" in pipeline_h

    # Scene depth/stencil is not sampled by presentation shaders. A renderbuffer
    # preserves depth/stencil testing and avoids allocating a sampleable texture.
    assert "glGenRenderbuffers(1, &m_depthStencilBuffer)" in pipeline
    assert "glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height)" in pipeline
    assert "glFramebufferRenderbuffer(" in pipeline
    assert "m_depthStencilTexture" not in pipeline + pipeline_h
    assert "glDeleteRenderbuffers(1, &m_depthStencilBuffer)" in pipeline

    # SGSR1 RGBY now gathers luma from the source texture directly; it must not
    # allocate a conversion FBO or an intermediate full-resolution texture.
    assert "vec4 gatherLuma(vec2 uv)" in sgsr
    assert "textureGather(u_texture, uv, 0)" in sgsr
    assert "textureGather(u_texture, uv, 1)" in sgsr
    assert "textureGather(u_texture, uv, 2)" in sgsr
    assert "dot(sourceSample.rgb, vec3(0.299, 0.587, 0.114))" in sgsr
    assert "glGenFramebuffers" not in sgsr
    assert "glGenTextures" not in sgsr
    assert "m_rgbY" not in sgsr + sgsr_h
    assert "glBindTexture(GL_TEXTURE_2D, inputTexture)" in sgsr
    assert "glReadPixels" not in sgsr
    assert "glBlitFramebuffer" not in sgsr
    assert "glCopyTex" not in sgsr
    assert "glGenFramebuffers" not in sgsr
    assert "destination_fbo={} readback=none extra_fbo=none" in sgsr
    assert "glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(callerFramebuffer))" in sgsr
    assert "sceneFramebuffer() const { return m_framebuffers[0]; }" in pipeline_h
    assert "pingPongFramebuffer() const { return m_framebuffers[1]; }" in pipeline_h
    assert "usesPingPong() const" in pipeline_h

    # Spatial/compute upscalers do not allocate their own presentation FBOs.
    # SGSR2 retains one reattached FBO for its temporal working/history targets.
    for renderer in (nis, mwsr, asr):
        assert "glGenFramebuffers" not in renderer
    assert sgsr2.count("glGenFramebuffers(") == 1
    assert "m_framebuffer" in sgsr2

    # Render Scale is not hidden behind the upscaler enable switch.
    setting_order = list(settings)
    assert setting_order.index("upscaling-enabled") < setting_order.index("upscale-method")
    assert "enable-if" not in settings["render-scale"]

    # Upscaling OFF selects the simple nearest presenter, while Render Scale
    # remains independently applied to capture dimensions.
    assert "g_upscalingEnabled.load(std::memory_order_relaxed) ?" in main_cpp
    assert "upscalingEnabled && presetScale > 0.f ?\n            presetScale : configuredScale" in main_cpp
    assert "((upscalingEnabled && presetScale > 0.f) ||" in main_cpp
    # The current Cocos frame/window/touch path must remain untouched.
    # Reduced output resolution is handled by Android's native buffer only
    # when shader upscaling and post-processing are disabled.
    assert "ANativeWindow_setBuffersGeometry(window, 0, 0, nativeFormat)" in main_cpp
    assert "ANativeWindow_setBuffersGeometry(\n                            window, bufferWidth, bufferHeight, nativeFormat" in main_cpp
    assert "g_androidNativeBufferScaleApplied.store(true" in main_cpp
    assert "!g_upscalingEnabled.load(std::memory_order_relaxed)" in main_cpp
    assert "post.effectCount() == 0" in main_cpp
    assert "if (g_androidNativeBufferScaleApplied.load(std::memory_order_relaxed))" in main_cpp
    assert "auto const gameWindowResized = applyGameWindowScale(effectiveScale);" not in main_cpp
    assert "view->setFrameSize(" not in main_cpp
    assert "bool applyGameWindowScale(" not in main_cpp
    assert "CCDirector::setOpenGLView" not in main_cpp
    assert "internalWidth = scaledDimension(width, boundedScale);" in main_cpp  # FBO fallback when native path is inactive
    assert "glBindFramebuffer(GL_FRAMEBUFFER, callerTarget.framebuffer)" in main_cpp
    assert "g_renderScaleRenderer.apply(sourceTexture" in main_cpp
    # Render Scale uses the portable shader presentation path; no unsupported
    # framebuffer blit or separate read/draw framebuffer targets are introduced.
    assert "g_postProcessPipeline.currentTexture()" in main_cpp
    assert "glBlitFramebuffer" not in main_cpp
    assert "GL_READ_FRAMEBUFFER" not in main_cpp
    assert "GL_DRAW_FRAMEBUFFER" not in main_cpp

    # The scene is sampled from the shared capture texture and presented to
    # the caller's framebuffer (FBO 0 in the normal Android game path).
    assert "g_postProcessPipeline.currentTexture()" in main_cpp
    assert "callerTarget.framebuffer" in main_cpp
    print("Shared FBO topology, SGSR1 RGBY no-copy path, and independent Render Scale checks passed.")


if __name__ == "__main__":
    main()
