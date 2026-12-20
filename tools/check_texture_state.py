from __future__ import annotations

from pathlib import Path


def main() -> None:
    main_source = Path("src/main.cpp").read_text(encoding="utf-8")
    pipeline_source = Path("src/render/PostProcessPipeline.cpp").read_text(encoding="utf-8")

    # Filtering is configured when the post-process key is prepared, not queried
    # and saved/restored on every frame.
    assert "g_postProcessPipeline.setTextureFiltering(linearSampling)" in main_source
    assert "glGetTexParameteriv" not in main_source
    assert "previousMinFilter" not in main_source
    assert "previousMagFilter" not in main_source

    assert "void PostProcessPipeline::setTextureFiltering(bool linear)" in pipeline_source
    assert "auto const filter = linear ? GL_LINEAR : GL_NEAREST;" in pipeline_source
    assert "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);" in pipeline_source
    assert "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);" in pipeline_source

    print("Texture filtering configuration self-check passed (no per-frame parameter query/restore).")


if __name__ == "__main__":
    main()
