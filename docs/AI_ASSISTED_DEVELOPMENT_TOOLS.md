# AI-assisted development tools

This repository can be worked on with several coding agents. These are developer tools only; they are not linked into the Android game and add no runtime dependency to the Geode mod.

## Recommended options

| Tool | What it contributes | What is actually free |
|---|---|---|
| [Google Antigravity CLI](https://github.com/google-antigravity/antigravity-cli) (agy) | Codebase-aware agent, multi-file edits, command execution, debugging and review | CLI has no software cost; personal-account model quota and available models depend on the signed-in account and may change |
| [Kilo Code](https://github.com/Kilo-Org/kilocode) | VS Code agent for plan, code, debug and review; supports multiple providers | Extension is open source/free; hosted model calls may cost money unless using an eligible free provider or local model |
| [OpenCode](https://github.com/anomalyco/opencode) | Terminal coding agent with multiple model providers and sessions | Client is open source/free; inference is BYO provider or local |
| [Aider](https://github.com/Aider-AI/aider) | Git-aware code edits, small reviewable commits and test-driven changes | Client is open source/free; model inference is BYO provider or local |
| [Ollama](https://github.com/ollama/ollama) + a code model | Local inference for private/offline review and code assistance | Runtime and open models can be free; requires a capable development PC and storage/RAM |

**Important pricing distinction:** a free agent/editor does not make a paid model free. Antigravity's personal quotas are account/model dependent; Kilo Code, OpenCode and Aider generally need a provider key or local model. Do not assume unlimited free inference.

**Avoid stale setup guides:** Google's Gemini CLI repository now says its individual free access moved to Antigravity CLI; use the current agy route for a personal Google account rather than assuming the older Gemini CLI workflow still has a free individual tier: https://github.com/google-gemini/gemini-cli

No hosted AI agent is auto-run on every pull request in this branch. The local Antigravity route uses the developer's own signed-in session; headless cloud automation needs an explicit supported credential/provider and safe permissions. This avoids committing secrets or allowing an untrusted pull request to execute an autonomous agent with repository access.

## Suggested model strategy

1. First choice for an interactive second opinion: Antigravity CLI (agy) after signing in with a personal Google account. Check current models and quota inside the CLI before assigning a large task.
2. For repeatable local work: OpenCode or Aider connected to Ollama. Choose a code-specialized model that fits the developer PC's memory. Avoid running large coding models on the Galaxy M14 (4 GB RAM).
3. For IDE work: Kilo Code in VS Code, configured with a local model or a provider with a confirmed free quota.

## Setup

### Antigravity CLI

Use Google's official install instructions; then start agy in the repository and complete Google sign-in:

~~~bash
curl -fsSL https://antigravity.google/cli/install.sh | bash
agy --version
cd BetterVisuals
agy
~~~

Official docs: https://antigravity.google/docs/cli/overview

### OpenCode / Aider + local Ollama

Install Ollama from https://ollama.com, pull a code model that fits the workstation, then configure OpenCode or Aider to use the local Ollama endpoint. Model names and memory requirements change; verify the current model card before downloading.

## Safe delegation policy for this repository

- Start with read-only architecture review and bug finding; ask the agent to cite exact file paths and lines.
- Permit edits only on a feature branch. Review every diff before accepting it.
- Require the agent to run the repository's static checks and report exact commands and exit codes.
- Never expose GitHub tokens, signing keys, Google API keys, or private credentials in prompts or logs.
- Do not grant unrestricted shell, network, or repository write permissions to an untrusted PR agent.
- No agent may claim a successful Android build or device test without an actual workflow result or device log.
- AI output is advisory. C++ compilation, source checks, workflow evidence, and on-device verification remain the acceptance gates.

## Project-specific review prompt

Use the shared instructions in [AGENTS.md](../AGENTS.md). For motion/depth work, explicitly preserve these constraints:

- Motion vectors are an approximate sprite-quad proxy. They include the frame-to-frame MVP change for captured sprites, but do not cover every Cocos primitive or all custom shaders.
- Depth remains painter-order proxy data, not physical scene depth.
- Never convert zOrder into a claim of geometric depth.
- Never enable SGSR2/ASR/FG temporal consumption merely because a texture exists; require valid-pixel coverage, matching dimensions, documented coordinate conventions, and runtime evidence.
- Keep spatial-upscaler fallback and normal game rendering intact.
