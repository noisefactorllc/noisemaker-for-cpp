"""Test package for the noisemaker-for-cpp port.

This file makes ``tests`` a regular package. Without it, ``tests`` is only a
namespace portion, so an unrelated ``tests`` package on ``PYTHONPATH`` or in
site-packages wins the import and every ``tests.*`` import fails.
"""
