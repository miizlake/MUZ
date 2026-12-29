# MUZ 0.8.0 — Bootstrap & Fixpoint Pipeline

The MUZ self-hosting bootstrap pipeline compiles the pure-MUZ compiler from a clean `build/selfhost/` directory through three stages and verifies a bit-exact SHA-256 fixpoint:

1. **Stage 0 → Stage 1**: Native C++20 compiler (`build/muz`) compiles `selfhost/muzc/main.muz` → `build/selfhost/stage1.mbc`.
2. **Stage 1 → Stage 2**: MUZ VM executes `stage1.mbc` (pure MUZ, zero C++ compiler delegation) to compile `selfhost/muzc/main.muz` → `build/selfhost/stage2.mbc`.
3. **Stage 2 → Stage 3**: MUZ VM executes `stage2.mbc` to compile `selfhost/muzc/main.muz` → `build/selfhost/stage3.mbc`.
4. **Fixpoint Check**: Confirms `sha256(stage2.mbc) == sha256(stage3.mbc)`.

## Verified Clean Bootstrap Artifacts (Phase 8.2)

Generated cleanly via `rm -rf build/selfhost && ./build/muz selfhost bootstrap` after the Phase 8.2 `types_compatible` primitive-type checking fix in `selfhost/muzc/semantic.muz`:

| Artifact | Size (bytes) | Duration (ms) | SHA-256 (verified via `sha256sum`) |
| --- | ---: | ---: | --- |
| `build/selfhost/stage1.mbc` | `1293975` | `68.0966` | `076f3e201e8b6320f9bc4936daca4cf5a8b92ff5b1cff80c7360920f3f4a7ec0` |
| `build/selfhost/stage2.mbc` | `1222618` | `50152.6` | `3020be71d2340d0cc9a9ab412bcb4cf793edc944e9ba4ff7e0ed983598819ede` |
| `build/selfhost/stage3.mbc` | `1222618` | `181607` | `3020be71d2340d0cc9a9ab412bcb4cf793edc944e9ba4ff7e0ed983598819ede` |

**Fixpoint (`stage2.mbc == stage3.mbc`): REACHED (bit-exact).**

Bytecode audit: `build/selfhost/stage2.mbc` contains **107 functions** and **41 unique builtins** (0 process/exec/spawn/C++ delegation builtins).

## Reproducing

```bash
make -j4 all
rm -rf build/selfhost && ./build/muz selfhost bootstrap
sha256sum build/selfhost/*.mbc
./build/muz selfhost independence
./build/muz selfhost test --stage stage2
./build/muz selfhost test --stage stage3
```

Every emitted `.mbc` artifact is validated by the canonical C++ bytecode verifier (`deserializeBytecode` / `validateBytecode`) before execution.
