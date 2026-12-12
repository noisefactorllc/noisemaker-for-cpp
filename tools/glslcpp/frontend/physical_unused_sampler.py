"""Prove which samplers of the exact Physical agent its CPU pass leaves unbound."""
from __future__ import annotations

import dataclasses
import hashlib

from .particle_stage_pins import current_stage

from .typed_ir import TypedExpression, TypedProgram

KEY = "points/physical:agent"
RAW_SHA256 = "06f3afef8efeaba67f1babf129ee107b06e860ec8458e270ce404fc770b46615"


def physical_lattice_casts(program: TypedProgram) -> tuple[TypedExpression, ...]:
    """Identify the unsigned coordinate conversions of the current wander lattice."""
    if program.key != KEY:
        return ()
    current = current_stage(KEY, hashlib.sha256(program.raw_source.encode()).hexdigest())
    if current is None:
        return ()
    if hashlib.sha256(repr(program.functions).encode()).hexdigest() != current["functions_sha256"]:
        raise ValueError("Physical noise lattice changed")
    noise = next(fn for fn in program.functions if fn.name == "noise2D")
    index = next(expr for statement in noise.body for expr in statement.expressions
                 if expr.kind == "declaration" and expr.symbol.name == "n")
    # n = uint(i.x) + uint(i.y) * 57u. The CPU clamps the cell after fract(p).
    x, product = index.children[0].children
    return x, product.children[0]


def omitted_physical_samplers(program: TypedProgram) -> frozenset[str]:
    """Return only the source-locked samplers that the CPU pass does not bind.

    Respawn uses the stored base color. The retained shader samples inputTex
    to detect changes in spawn color.
    """
    if program.key != KEY:
        return frozenset()
    digest = hashlib.sha256(program.raw_source.encode()).hexdigest()
    current = current_stage(KEY, digest)
    if current is not None:
        if ("inputTex" in program.resources.samplers
                or any(d.symbol.name == "inputTex" for d in program.declarations)
                or hashlib.sha256(repr(program.functions).encode()).hexdigest()
                != current["functions_sha256"]):
            raise ValueError("Physical respawn sampler or reference drift")
        return frozenset()
    if digest != RAW_SHA256:
        raise ValueError("Physical unused-sampler source identity changed")
    targets = [d for d in program.declarations if d.symbol.name == "inputTex"]
    if (len(targets) != 1 or targets[0].type.display() != "sampler2D"
            or targets[0].symbol.storage != "uniform" or targets[0].initializer is not None
            or program.resources.uniforms.count("inputTex") != 1
            or program.resources.samplers.count("inputTex") != 1):
        raise ValueError("Physical unused-sampler declaration changed")
    target = targets[0].symbol.id
    references = 0

    def audit(value):
        nonlocal references
        if isinstance(value, TypedExpression):
            if value.symbol_id == target or (value.symbol is not None and value.symbol.id == target):
                references += 1
        if dataclasses.is_dataclass(value):
            for field in dataclasses.fields(value):
                audit(getattr(value, field.name))
        elif isinstance(value, (tuple, list)):
            for child in value:
                audit(child)

    audit(program.functions)
    for declaration in program.declarations:
        audit(declaration.initializer)
    if references == 0:
        raise ValueError("Physical inputTex has no typed reference")
    return frozenset()
