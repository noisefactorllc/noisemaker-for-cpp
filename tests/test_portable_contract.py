"""Tests for Portable v2 definition validation and new 2.x definition metadata."""

from __future__ import annotations

import unittest

from tools.dsl import generate_effect_catalog as catalog


class PortableContractTests(unittest.TestCase):
    def _valid_v2(self) -> dict:
        return {
            "format": "noisemaker-portable-effect",
            "version": 2,
            "name": "Sample",
            "namespace": "user",
            "func": "sample",
            "tiling": "overlap",
            "samplingRadius": {"max": [{"px": 4, "renderScale": True}, {"param": "radius", "scale": 2, "min": 0, "max": 32, "abs": True}]},
            "loopLevel": "exact",
            "includes": ["shared/hash.glsl"],
            "cooperatingGroups": [
                {"group": "particles", "role": "reader", "resources": {"global_xyz": "read"}},
            ],
            "globals": {
                "radius": {"type": "float", "default": 2.0},
                "heightTex": {
                    "type": "surface",
                    "default": "none",
                    "unset": "chain",
                    "ui": {"category": "input", "label": "height map"},
                    "displayOrder": 1,
                },
                "jitterSeed": {
                    "type": "int",
                    "default": 1,
                    "inheritsSeed": True,
                },
            },
            "passes": {
                "main": {"program": "main"},
            },
        }

    def test_valid_portable_v2_definition_is_accepted(self) -> None:
        doc = self._valid_v2()
        catalog.validate_portable_definition(doc)

    def test_unsupported_format_version_fails_closed(self) -> None:
        for mutation in (
            {"version": 3},
            {"version": 1},
            {"version": "2"},
            {"formatVersion": 3},
            {"format": "other-portable-format"},
        ):
            doc = self._valid_v2()
            doc.update(mutation)
            with self.subTest(mutation=mutation):
                with self.assertRaises(catalog.CatalogError):
                    catalog.validate_portable_definition(doc)

    def test_invalid_metadata_fields_fail_closed(self) -> None:
        bad_cases = [
            {"tiling": "tiled"},
            {"tiling": "overlap", "tilingReason": "not allowed"},
            {"tiling": "overlap", "samplingRadius": None},
            {"tiling": "overlap", "samplingRadius": {"px": 2, "param": "radius"}},
            {"tiling": "overlap", "samplingRadius": {"param": "missing"}},
            {"tiling": "overlap", "samplingRadius": {"param": "radius", "min": 10, "max": 5}},
            {"tiling": "overlap", "samplingRadius": {"max": []}},
            {"tiling": "exact", "samplingRadius": 1},
            {"tiling": "none", "tilingReason": "   ", "samplingRadius": None},
            {"tiling": "exact", "samplingRadius": 0, "textures": {"st": {"persistent": True}}},
            {"tiling": "exact", "samplingRadius": 0, "passes": {"main": {"program": "main", "inputs": {"p": "feedback"}}}},
            {"tiling": "exact", "samplingRadius": 0, "passes": {"main": {"program": "main", "drawMode": "points"}}},
            {
                "tiling": "exact",
                "samplingRadius": 0,
                "textures": {"_buf": {"width": "screen", "height": "screen"}},
                "passes": {
                    "part": {
                        "program": "part",
                        "viewport": {"x": 0, "y": 0, "width": 64, "height": 64},
                        "inputs": {"inputTex": "inputTex"},
                        "outputs": {"fragColor": "_buf"},
                    },
                    "show": {
                        "program": "show",
                        "inputs": {"b": "_buf"},
                        "outputs": {"fragColor": "outputTex"},
                    },
                },
            },
            {"loopLevel": "approximate"},
            {"includes": ["shared/../hash.glsl"]},
            {"includes": ["shared/b.glsl", "shared/a.glsl"]},
            {"cooperatingGroups": [{"group": "particles", "role": "invalid", "resources": {"global_xyz": "read"}}]},
            {"globals": {"amount": {"type": "float", "unset": "chain"}}},
            {"globals": {"blendTex": {"type": "surface", "unset": "bogus"}}},
        ]
        for mutation in bad_cases:
            doc = self._valid_v2()
            doc.update(mutation)
            with self.subTest(mutation=mutation):
                with self.assertRaises(catalog.CatalogError):
                    catalog.validate_portable_definition(doc)

    def test_tiling_viewport_stateless_controls_are_accepted(self) -> None:
        cleared_partial_vp = self._valid_v2()
        cleared_partial_vp.update({
            "tiling": "exact",
            "samplingRadius": 0,
            "textures": {"_buf": {"width": "screen", "height": "screen"}},
            "passes": {
                "part": {
                    "program": "part",
                    "clear": True,
                    "viewport": {"x": 0, "y": 0, "width": 64, "height": 64},
                    "inputs": {"inputTex": "inputTex"},
                    "outputs": {"fragColor": "_buf"},
                },
                "show": {
                    "program": "show",
                    "inputs": {"b": "_buf"},
                    "outputs": {"fragColor": "outputTex"},
                },
            },
        })
        catalog.validate_portable_definition(cleared_partial_vp)

        full_volume_vp = self._valid_v2()
        full_volume_vp.update({
            "tiling": "exact",
            "samplingRadius": 0,
            "globals": {"volumeSize": {"type": "int", "default": 64, "min": 16, "max": 128, "uniform": "volumeSize"}},
            "textures": {
                "volumeCache": {"width": {"param": "volumeSize"}, "height": {"param": "volumeSize", "power": 2}},
            },
            "passes": {
                "gen": {
                    "program": "gen",
                    "viewport": {"x": 0, "y": 0, "width": {"param": "volumeSize"}, "height": {"param": "volumeSize", "power": 2}},
                    "inputs": {},
                    "outputs": {"fragColor": "volumeCache"},
                },
            },
        })
        catalog.validate_portable_definition(full_volume_vp)


if __name__ == "__main__":
    unittest.main()
