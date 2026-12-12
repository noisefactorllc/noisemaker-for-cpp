"""Typed stage identities for particle respawn and persistent birth color."""

from __future__ import annotations

_PINS = {
    "points/dla:agent": {
        "raw_bytes": 7487,
        "raw_sha256": "6086b8558481afd20c20a262c525a81643e062dab622c80ef4695dfe2db84063",
        "norm_bytes": 5681,
        "norm_sha256": "d3c7fda8078e3a1a5e3ebbe5e6cb8b4cde2e628bb3b72c991b4e43961775a347",
        "functions_sha256": "bd63158a60a57899b54c6f15b417b5e78377eaa457d8d5d87f4832f1b5c1e0bc",
        "whole_sha256": "6b4dd36a519b0a7288bcd136677c7fff25c88a1121a7b00cc7d4a64f1470e044",
        "interface_sha256": "9ca53117e5fd4dccf0e2efa25b01604f56137ca45d51fde9c1d3da12d1a02057",
        "function_span": "48:1-52:2",
        "diffuse_spans": ('199:9-199:74', '205:9-205:74', '211:9-211:74'),
    },
    "points/flock:agent": {
        "raw_bytes": 10910,
        "raw_sha256": "6f76ac69b3d08dd44b649976fb9af4ca4dc8900f0afbe0d1009235ed740a33bc",
        "norm_bytes": 9277,
        "norm_sha256": "8f8ebbe27c96fcd56af93d6868ad91b9bb171902201c3147a2261c476850a3f9",
        "functions_sha256": "7dae4beda9dbe7d8e93b53381591c1dd659c929d649d1b4dd022ef26c3d20c84",
        "whole_sha256": "1b5b235317dce62b689dca0e445e54073817c6fe465dd71047ad1ac7a6998dbe",
        "interface_sha256": "e5181c51ccb7fb085dd27098bc25aa1afa85700230a4c039e11def0418df6dff",
        "function_span": "46:1-50:2",
        "diffuse_spans": ('334:5-334:70',),
    },
    "points/flow:agent": {
        "raw_bytes": 7193,
        "raw_sha256": "aad6cd922fcccc6db3411925fdeec014b91c631402fc3e66daf0f5a33bea1f24",
        "norm_bytes": 5827,
        "norm_sha256": "d583e5b55a17ae3a7789608b4399334656c5b52434b795bb0faa5bc528ce3e8f",
        "functions_sha256": "d809fc5429f3c43bc1c4b5cf82628f7c377657c9ff50e077a9cf12738b79a5a8",
        "whole_sha256": "ffaac421d4aeaefa23b404091c945f66da2dd37875f363a53beb778f53a33b20",
        "interface_sha256": "e5a8d5e742d423df69f8e05c42ef1a31db830aa1ff47d26516c291d775fbc9b2",
        "function_span": "45:1-49:2",
        "diffuse_spans": ('196:5-196:70',),
    },
    "points/hydraulic:agent": {
        "raw_bytes": 7643,
        "raw_sha256": "2385a6f6cd1a235a8db96f7b933394c9beaf089b300956943883dcc90a6a83c4",
        "norm_bytes": 5921,
        "norm_sha256": "bedac3ad237ac2545bdebcf8828ec2944ff21ef43ec2c5b9a9ce5b4feaba03b7",
        "functions_sha256": "b72729c411c3eacb844db58b257aee6e8a8285734330ae86e528da0f821cded7",
        "whole_sha256": "4f544c8e2d7f4e911d608b9263a50af2a4c6c898c225994aa44521b6f54912f9",
        "interface_sha256": "b0f62f5ce6c38a6b5b293d50e2650b4316495499d03336c8874693f31ab3171e",
        "function_span": "43:1-47:2",
        "diffuse_spans": ('230:5-230:70',),
    },
    "points/lenia:agentField": {
        "raw_bytes": 4717,
        "raw_sha256": "10216b6e848e062392edf02f2b7bafbfdbbce53f588eff37d1f7e29a35c0108b",
        "norm_bytes": 3220,
        "norm_sha256": "d39182db719eed0b3351b2a131e8fdeb69ed27bc0de2e5c87c3930d0a2d72c3d",
        "functions_sha256": "ce597c5fe6c8fb1da77ed7eb62644c7fee9603157dcd7fe36db2fb3f73ae14e3",
        "whole_sha256": "e66a6b9fccc15f6ef442d79b593fbc212c8b74ac9d4458a09e891cfc1562cd4e",
        "interface_sha256": "5b5fa5d181ac657f71432ad4cf7ab422224a077a66132517ed50c967c40fc0e3",
        "function_span": "44:1-48:2",
        "diffuse_spans": ('143:5-143:70',),
    },
    "points/life:agent": {
        "raw_bytes": 9702,
        "raw_sha256": "15c2644701f71406c91391b8a8e39ff1cf562a656aadf169c80942c9a23f3dab",
        "norm_bytes": 7716,
        "norm_sha256": "1335dc539bcddf076d85aedff3c69485658724f32d2b1ed4c9366e08481ba295",
        "functions_sha256": "bbf9645fbdc7dfeef3f3d0eaefb6e2e1524de55437a0e01d9e7918ade4489b0b",
        "whole_sha256": "fba29767cc928f80360a9d087278473983727b8c1f75955a9fca8bd5e7656912",
        "interface_sha256": "b713023e83939ab47a1dfe1857eef35cb7c096430e89d3f56ffd53f0d738d50d",
    },
    "points/physarum:agent": {
        "raw_bytes": 6206,
        "raw_sha256": "73538a96778bca8c82a82e21ba891d7d04cea737e7f8b1f3c91b8a725eeb8dec",
        "norm_bytes": 4742,
        "norm_sha256": "4a773ea192533dbf21155c188fea2892a383a01f0d01389589e312f910cc450f",
        "functions_sha256": "160ba7a7a66ca3252ea04488bd72d384523fd14bf176c51cbf608cf097e09a6e",
        "whole_sha256": "ebfe4f10b04fb9c1471b7ef3bc498f9a2f108ea1dd19bf7a85bb067fff237a65",
        "interface_sha256": "ef428c57364d5e00c63e3d1520f46e88c2a7c5b4db2db9b7ebc76ef9cb605492",
        "function_span": "42:1-46:2",
        "diffuse_spans": ('173:5-173:70',),
    },
    "points/physical:agent": {
        "raw_bytes": 5427,
        "raw_sha256": "ce1e165d97c42ea0d455214fadc6101a80c6c72a4e3aa9e8e0214ad68428b1f2",
        "norm_bytes": 3894,
        "norm_sha256": "bfa50c9c7fdf7d6441fd453b7783be67d0405ce19da2ccb26a0a3929b4d77e68",
        "functions_sha256": "e1e1f83fba4020773413c1e98df357428fbf23832d7fa8a6594461fca4d4b33e",
        "whole_sha256": "0a227ebe18298c84bdec9b09c32c0361514cd5f27e41a0815a7c5f185a4e9656",
        "interface_sha256": "7b85ccd974fe21793a715858e7ebbc06645ce61483f5e01b4533b2c24dae1c47",
        "function_span": "42:1-46:2",
        "diffuse_spans": ('169:9-169:74',),
    },
    "render/pointsEmit:init": {
        "raw_bytes": 5770,
        "raw_sha256": "0f30e7db083b84345f464934d858a6b99806c386da8f4219b54ab16ab41fb864",
        "norm_bytes": 3905,
        "norm_sha256": "faa9c74655f811420e659de51562317b0b302978c437141733bc6ed970ef1041",
        "functions_sha256": "6e83d060e67c8435295a137b5b4b2dd74df386e9e69565e58053acac7c1d0c6d",
        "whole_sha256": "363b7cb9d32c191ef4bdf2e916e1c2e8a06d5316efe2850068c733fdf5cd0228",
        "interface_sha256": "e123d8b1d9a638815635ba8ea41bc7a1b15d4fc3af7e271436d18b51138d8ca9",
    },
}


def current_stage(key: str, source_hash: str | None) -> dict | None:
    pin = _PINS.get(key)
    return pin if pin is not None and source_hash == pin["raw_sha256"] else None


def stage_profile(key: str, source_hash: str | None, retained: dict) -> dict:
    # A stage's operation inventory is the same in both editions. Every
    # identity field is selected together, before the caller checks the IR.
    current = current_stage(key, source_hash)
    return {**retained, **current} if current else retained
