# Glossary Map

This repo has multiple domain contexts. Read the glossary for the context you're working in; game contexts build on the
engine's vocabulary (Scene, Module, Level, …) without redefining it.

| Context     | Glossary                            | ADRs                     | Covers                                    |
|-------------|-------------------------------------|--------------------------|-------------------------------------------|
| Engine      | `docs/GLOSSARY.md`                  | `docs/adr/`              | `src/engine/`, Sandbox, system-wide rules |
| Networking  | `src/engine/networking/GLOSSARY.md` | `docs/adr/`              | The `networking` Engine Module            |
| Game Target | `games/<name>/GLOSSARY.md`          | `games/<name>/docs/adr/` | That game, under `games/<name>/`          |

An Engine Module with a vocabulary of its own keeps it in `src/engine/<module>/GLOSSARY.md`. A game's glossary and ADRs
exist only once it needs them. System-wide decisions (anything that binds more than one context) stay in `docs/adr/`.
