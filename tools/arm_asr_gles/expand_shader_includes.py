#!/usr/bin/env python3
"""Expand Arm ASR GLSL includes without rewriting shader semantics.

The expander resolves quoted includes relative to the including file first,
then against the pinned Arm Generic Library include roots. It preserves all
other GLSL/preprocessor directives for the later dialect adapter/compiler.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"\s*(?://.*)?$', re.M)


class IncludeExpansionError(RuntimeError):
    pass


def expand(source_path: Path, include_roots: list[Path]) -> str:
    roots = [root.resolve() for root in include_roots]
    once: set[Path] = set()
    active: list[Path] = []

    def resolve(name: str, parent: Path) -> Path:
        candidates = [parent / name, *(root / name for root in roots)]
        for candidate in candidates:
            resolved = candidate.resolve()
            if resolved.is_file() and any(
                resolved == root or root in resolved.parents
                for root in [parent.resolve(), *roots]
            ):
                return resolved
        raise IncludeExpansionError(
            f"cannot resolve include {name!r} from {parent}"
        )

    def visit(path: Path) -> str:
        path = path.resolve()
        if path in active:
            chain = " -> ".join(str(p) for p in [*active, path])
            raise IncludeExpansionError(f"include cycle: {chain}")
        if path in once:
            return f"// [include skipped: {path.name} already expanded]\n"

        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeError) as error:
            raise IncludeExpansionError(f"cannot read {path}: {error}") from error

        active.append(path)
        try:
            def replace(match: re.Match[str]) -> str:
                included = resolve(match.group(1), path.parent)
                return (
                    f"\n// [begin include: {included.name}]\n"
                    + visit(included)
                    + f"\n// [end include: {included.name}]\n"
                )

            expanded = INCLUDE.sub(replace, text)
            # GLSL permits #version only in the top-level translation unit.
            # Strip desktop version directives from included headers.
            if path != source_path.resolve():
                expanded = re.sub(r"^[ \\t]*#\\s*version\\b[^\\n]*(?:\\n|$)", "", expanded, flags=re.M)
            if re.search(r"^\s*#\s*include\b", expanded, re.M):
                raise IncludeExpansionError(
                    f"unsupported include syntax remains in {path}"
                )
            if re.search(r"^\s*#\s*pragma\s+once\b", text, re.M):
                once.add(path)
            return expanded
        finally:
            active.pop()

    return visit(source_path)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shader", type=Path, required=True)
    parser.add_argument(
        "--include-root",
        type=Path,
        action="append",
        default=[],
        help="additional include root; may be repeated",
    )
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    default_roots = [
        Path("third_party/ArmASR/include/gpu"),
        Path("third_party/ArmASR/include"),
    ]
    try:
        result = expand(args.shader, [*args.include_root, *default_roots])
        if re.search(r"^\s*#\s*include\b", result, re.M):
            raise IncludeExpansionError("expanded shader still contains #include")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(result, encoding="utf-8")
    except IncludeExpansionError as error:
        print(f"arm-asr-include-expander: error: {error}", file=sys.stderr)
        return 2
    print(f"expanded includes: {args.shader} -> {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
