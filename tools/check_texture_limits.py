from __future__ import annotations

from pathlib import Path


def main() -> None:
    source = Path("src/main.cpp").read_text(encoding="utf-8")

    # The Cocos game-window path already owns its internal dimensions. This
    # hardware-limit fallback is only used when that path is unavailable.
    marker = "static GLint cachedMaxTextureSize = 0;"
    start = source.index(marker, source.index("GLsizei internalWidth = width;"))
    end = source.index("auto const needsPresentation", start)
    block = source[start:end]

    assert "glGetIntegerv(GL_MAX_TEXTURE_SIZE, &cachedMaxTextureSize)" in block
    assert "cachedMaxTextureSize <= 0" in block
    assert "static_cast<float>(cachedMaxTextureSize) / static_cast<float>(width)" in block
    assert "static_cast<float>(cachedMaxTextureSize) / static_cast<float>(height)" in block
    assert "std::min(effectiveScale, maxDimensionScale)" in block
    assert "scaledDimension(width, boundedScale)" in block
    assert "scaledDimension(height, boundedScale)" in block

    # Do not clamp width and height independently: that would distort aspect ratio.
    assert "scaledDimension(width, effectiveScale)" not in block
    assert "scaledDimension(height, effectiveScale)" not in block

    print("Render-target texture-limit aspect-ratio self-check passed.")


if __name__ == "__main__":
    main()
