"""Authenticate shared hash forwarders and source-local hash arithmetic."""

from __future__ import annotations

import hashlib
from pathlib import Path

from .preprocess import include_digest
from .typed_ir import TypedFunction, TypedProgram

# Each entry pairs the upstream stage include digest with the typed definitions
# after that stage's define lowering and loop proofs. Call sites stay in the
# ordinary expression validator.
_LOCKS = {
    "filter/cellRefract:cellRefract": (
        "853972eef3906976a8580cae834d843217e784b7c3820524d5de6fbec581555d",
        "5f8651f45781100a2b310fac968601c9782b246d48cfb10e1367eaefe437667c"),
    "filter/kaleido:kaleido": (
        "6557d7321409f70b0ceab07189796a569332809f2b7217fb7ec63bd99ae65d4b",
        "cb7edcde8c7f6585dcb78f3d8fd4e8e92a25a63c6b9ed331ee33d25fbac87683"),
    "synth/navierStokes:nsSplat": (
        "db84f3c7b6f52695fa0ab9d97591532c4aa6de6601338e75fa413e14c89be3a4",
        "aba20f6980e6219348c5c048381117263cb01013cbbb6f6a802de41827a55188"),
    "synth/noise:noise": (
        "9009a87d2e695349b0c334a859dca722c6b68145622ebad6e243b79b7eabef2b",
        "6e46a6d790e227ac2823058695e08eb0ddf613a28ebd239a28649e83dc9a2b20"),
}


def authenticate(program: TypedProgram, source_hash: str | None) -> tuple[TypedFunction, ...]:
    if '#include "shared/hash.glsl"' not in program.raw_source:
        return ()
    if program.key not in _LOCKS:
        raise ValueError("unexpected shared hash consumer")
    stage, functions = _LOCKS[program.key]
    raw = program.raw_source.encode("utf-8")
    path = "glsl/" + program.key.split(":")[1] + ".glsl"
    dependency = "shared/hash.glsl"
    library = (Path(__file__).resolve().parents[1] / dependency).read_bytes()
    if (hashlib.sha256(raw).hexdigest() != source_hash or
            include_digest(path, raw, [(dependency, library)]) != stage):
        raise ValueError("shared hash source or dependency drift")
    helpers = tuple(fn for fn in program.functions if fn.name.startswith("nm_"))
    if hashlib.sha256(repr(helpers).encode("utf-8")).hexdigest() != functions:
        raise ValueError("shared hash typed definition drift")
    return helpers

# These filters define their own nm_hash_u32, distinct from shared/hash.glsl.
# Bind the entire analyzed stage, including every shift, mask and shift count.
_LOCAL_HASH = {
    "filter/fibers:fibers": (
        "aede248de0ba0eed115e0f25f6146d40cf30ac7614a087f4083cd0f9e0ff407a",
        "fcfbdfb793e9f7128c8650513b017ef43dc869ca5b0a26216a0cbfa0eeb7fb04"),
    "filter/scratches:scratches": (
        "bfafcbc849285c592f40773eaa9c3108b172c8c565e3fd0df63b130a9ddb629b",
        "b5c7d53e3c003eee972342ed5cf8e010c9dd184f2c28b5b68512fefab8c48af0"),
    "filter/strayHair:strayHair": (
        "655deb2cc6000cd4156a22ea58e9156badaf87949ba2b8b2dd6bc58f961d942f",
        "55b584c7fb0e28b9db052c199b63dd34dca27cb1c88518dcdc351276e4ccb820"),
}


def authenticate_local(program: TypedProgram, source_hash: str | None) -> bool:
    if program.key not in _LOCAL_HASH:
        return False
    source, typed = _LOCAL_HASH[program.key]
    if (source_hash != source or
            hashlib.sha256(program.raw_source.encode()).hexdigest() != source or
            hashlib.sha256(repr(program).encode()).hexdigest() != typed):
        raise ValueError("local hash source or typed program drift")
    return True
