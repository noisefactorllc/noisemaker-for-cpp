"""Exact live Kernel9 call proof for the three dynamic convolution programs."""
from __future__ import annotations

import hashlib

from .typed_ir import (FixedArrayInParameterProof, FixedArrayParameterProof,
                       TypedExpression)
from . import fixed_array_in_parameter_proof as base
from . import dynamic_array_reads_profile

LOCKS = {
    'filter/cellRefract:cellRefract': {'raw': '4e88b245fa7de60ebe5a2731d3c739ec21e127b0f67fb1b67e6f24c4a2e76b2f',
 'norm': '39b465d1fbbff9989af45e89839c30cd17b424cbebbf882c8f2ee53d8104743d',
 'functions': '700c1f6b43e77c564e8e25c9499500030dfc8d3429d5587bf7441732d95e4811',
 'interface': '100ba0facd71db8680bfcc4743b7cd19f224d51e218177aa7d0d2c4a01e9bccc',
 'whole': 'db378da7ad2e48124641a2ba0a8c2e13a987cf7c6acfb44cf970d24bc5f3c36c',
 'defines': [['KERNEL', 'str', 'int'], ['SHAPE', 'str', 'int']],
 'bindings': ['KERNEL:int',
              'SHAPE:int',
              'inputTex:sampler2D',
              'time:float',
              'seed:int',
              'resolution:vec2',
              'tileOffset:vec2',
              'fullResolution:vec2',
              'scale:float',
              'cellScale:float',
              'cellSmooth:float',
              'variation:float',
              'speed:float',
              'refractAmt:float',
              'direction:float',
              'wrap:int',
              'effectWidth:float'],
 'array_ids': [37, 38, 39, 40, 41, 43, 135, 141, 142, 167, 168, 188, 189, 198, 199],
 'census': [1, 9, 151, 142, 126, 3, 129, 8, 13],
 'convolve': [85, 16, [[42, 'localUV', 'vec2', 'in'], [43, 'kernel', 'float[9]', 'in'], [44, 'divide', 'bool', 'in']]],
 'main': [90, 17],
 'dispatch': [84, 1],
 'loop': [[138, 9, 48]],
 'reach': ['cells',
           'convolutionKernel',
           'convolve',
           'derivatives',
           'desaturate',
           'hsv2rgb',
           'loadKernels',
           'main',
           'map',
           'nm_lattice_ivec2',
           'nm_pcg3d',
           'nm_seed_u32',
           'outline',
           'pixellate',
           'polarShape',
           'posterize',
           'prng',
           'rgb2hsv',
           'shadow',
           'shapeDistance',
           'smin',
           'sobel'],
 'local_calls': [['derivatives', 141, 'deriv_x'],
                 ['derivatives', 142, 'deriv_y'],
                 ['outline', 167, 'sobel_x'],
                 ['outline', 168, 'sobel_y'],
                 ['shadow', 188, 'sobel_x'],
                 ['shadow', 189, 'sobel_y'],
                 ['sobel', 198, 'sobel_x'],
                 ['sobel', 199, 'sobel_y']],
 'global_calls': [['convolutionKernel', 39, 'blur'],
                  ['convolutionKernel', 41, 'edge2'],
                  ['convolutionKernel', 37, 'emboss'],
                  ['convolutionKernel', 38, 'sharpen'],
                  ['convolutionKernel', 41, 'edge2']]},
    'filter/kaleido:kaleido': {'raw': '36479ec59c6869fcdfeb7284fde57988e4b1e111866b3108c410ee96af5bf547',
 'norm': '0603a2ec5fa0666c25cdf256bb389ebcade08d1ddede95c7bd627fbfd9c23fce',
 'functions': '3b16d7c5b0049ba5f4e049c40e8b0dbea9f2f6f357dcce2211c20c0750908e2c',
 'interface': '97d42df48a591d945d86f85474ce3cf100df37d86d6becf6ac7a791d8bdcbffd',
 'whole': '1d0dfc314e0b84df3ff3114364c8fa08b11973ada2c95e572d951d343f24b106',
 'defines': [['DIRECTION', 'str', 'int'], ['KERNEL', 'str', 'int'], ['LOOP_OFFSET', 'str', 'int'], ['METRIC', 'str', 'int']],
 'bindings': ['DIRECTION:int',
              'KERNEL:int',
              'LOOP_OFFSET:int',
              'METRIC:int',
              'inputTex:sampler2D',
              'resolution:vec2',
              'tileOffset:vec2',
              'fullResolution:vec2',
              'time:float',
              'wrap:bool',
              'seed:int',
              'speed:float',
              'loopScale:float',
              'kaleido:float',
              'effectWidth:float'],
 'array_ids': [35, 36, 37, 38, 39, 100, 274, 280, 281, 307, 308, 352, 353, 384, 385],
 'census': [1, 9, 150, 141, 126, 3, 129, 8, 12],
 'convolve': [137, 16, [[99, 'uv', 'vec2', 'in'], [100, 'kernel', 'float[9]', 'in'], [101, 'divide', 'bool', 'in']]],
 'main': [145, 12],
 'dispatch': [136, 1],
 'loop': [[277, 9, 18]],
 'reach': ['bicubicValue',
           'blendBicubic',
           'blendLinearOrCosine',
           'catmullRom3',
           'catmullRom3x3Value',
           'catmullRom4',
           'catmullRom4x4Value',
           'circles',
           'constant',
           'convolutionKernel',
           'convolve',
           'derivatives',
           'desaturate',
           'diamonds',
           'getMetric',
           'hsv2rgb',
           'kaleidoscope',
           'loadKernels',
           'main',
           'map',
           'mod289_2',
           'mod289_3',
           'nm_lattice_ivec2',
           'nm_pcg3d',
           'nm_seed_u32',
           'offset',
           'outline',
           'periodicFunction',
           'permute3',
           'pixellate',
           'positiveModulo',
           'posterize',
           'quadratic3',
           'quadratic3x3Value',
           'randomFromLatticeCell',
           'rgb2hsv',
           'rings',
           'shadow',
           'shape',
           'simplexValue',
           'sineNoise',
           'sobel',
           'value'],
 'local_calls': [['derivatives', 280, 'deriv_x'],
                 ['derivatives', 281, 'deriv_y'],
                 ['outline', 307, 'sobel_x'],
                 ['outline', 308, 'sobel_y'],
                 ['shadow', 352, 'sobel_x'],
                 ['shadow', 353, 'sobel_y'],
                 ['sobel', 384, 'sobel_x'],
                 ['sobel', 385, 'sobel_y']],
 'global_calls': [['convolutionKernel', 37, 'blur'],
                  ['convolutionKernel', 39, 'edge2'],
                  ['convolutionKernel', 35, 'emboss'],
                  ['convolutionKernel', 36, 'sharpen']]},
'classicNoisedeck/cellRefract:cellRefract': {'raw': 'ada20a78762ccfa36b83995b7020f37e434e23da20650027ffa1784a8344430b',
                                              'norm': '22a9d4448ac02c076f341b47ae06b81ca8a2d4929b6f54f55912aee1f7784ab3',
                                              'functions': '0c378d67a979c337fa8da37bc1e860cb4153e22bb52710c10b9dab64deb3e395',
                                              'interface': '39670d2ea49f74231e7cdde899771c86db06a3d32d70cfbc935ef0ebc3ff8c86',
                                              'whole': 'b7425e6a68f2e2b163862cee80a0004d79a4c5356fd3ff7e791b19ecf85acaee',
                                              'defines': [['KERNEL', 'str', 'int'],
                                                          ['SHAPE', 'str', 'int']],
                                              'bindings': ['KERNEL:int',
                                                           'SHAPE:int',
                                                           'inputTex:sampler2D',
                                                           'time:float',
                                                           'seed:int',
                                                           'resolution:vec2',
                                                           'tileOffset:vec2',
                                                           'fullResolution:vec2',
                                                           'scale:float',
                                                           'cellScale:float',
                                                           'cellSmooth:float',
                                                           'variation:float',
                                                           'speed:float',
                                                           'refractAmt:float',
                                                           'direction:float',
                                                           'wrap:int',
                                                           'effectWidth:float'],
                                              'array_ids': [19,
                                                            20,
                                                            21,
                                                            22,
                                                            23,
                                                            25,
                                                            103,
                                                            109,
                                                            110,
                                                            133,
                                                            134,
                                                            154,
                                                            155,
                                                            164,
                                                            165],
                                              'census': [1, 9, 151, 142, 126, 3, 129, 8, 13],
                                              'convolve': [68,
                                                           16,
                                                           [[24, 'localUV', 'vec2', 'in'],
                                                            [25, 'kernel', 'float[9]', 'in'],
                                                            [26, 'divide', 'bool', 'in']]],
                                              'main': [73, 17],
                                              'dispatch': [67, 1],
                                              'loop': [[106, 9, 48]],
                                              'reach': ['cells',
                                                        'convolutionKernel',
                                                        'convolve',
                                                        'derivatives',
                                                        'desaturate',
                                                        'hsv2rgb',
                                                        'loadKernels',
                                                        'main',
                                                        'map',
                                                        'outline',
                                                        'pcg',
                                                        'pixellate',
                                                        'polarShape',
                                                        'posterize',
                                                        'prng',
                                                        'rgb2hsv',
                                                        'shadow',
                                                        'shapeDistance',
                                                        'smin',
                                                        'sobel'],
                                              'local_calls': [['derivatives', 109, 'deriv_x'],
                                                              ['derivatives', 110, 'deriv_y'],
                                                              ['outline', 133, 'sobel_x'],
                                                              ['outline', 134, 'sobel_y'],
                                                              ['shadow', 154, 'sobel_x'],
                                                              ['shadow', 155, 'sobel_y'],
                                                              ['sobel', 164, 'sobel_x'],
                                                              ['sobel', 165, 'sobel_y']],
                                              'global_calls': [['convolutionKernel', 21, 'blur'],
                                                               ['convolutionKernel', 23, 'edge2'],
                                                               ['convolutionKernel', 19, 'emboss'],
                                                               ['convolutionKernel', 20, 'sharpen'],
                                                               ['convolutionKernel', 23, 'edge2']]},
 'classicNoisedeck/kaleido:kaleido': {'raw': '2cf9e5528e3b19debec7e9761afbcf0f47452a124dd4bef74b907b2ee67f9642',
                                      'norm': '2a44d7dee6d355166a8f92e8ef91e4dee07a4116b025f8044212cfbccb86397c',
                                      'functions': '66c8cb3b21b986fdadc492c6046f86a3fdaf4973d7e0b93e257e7dd3fad4989e',
                                      'interface': '72e57face8e787b4c47526f6ec0ab8e4ec1f296eea652beebd94931e4e60fb9e',
                                      'whole': '055e9395c72c32535bf7a01caa69c49ff861996385c37f31f56b96a51ea1e977',
                                      'defines': [['DIRECTION', 'str', 'int'],
                                                  ['KERNEL', 'str', 'int'],
                                                  ['LOOP_OFFSET', 'str', 'int'],
                                                  ['METRIC', 'str', 'int']],
                                      'bindings': ['DIRECTION:int',
                                                   'KERNEL:int',
                                                   'LOOP_OFFSET:int',
                                                   'METRIC:int',
                                                   'inputTex:sampler2D',
                                                   'resolution:vec2',
                                                   'tileOffset:vec2',
                                                   'fullResolution:vec2',
                                                   'time:float',
                                                   'wrap:bool',
                                                   'seed:int',
                                                   'speed:float',
                                                   'loopScale:float',
                                                   'kaleido:float',
                                                   'effectWidth:float'],
                                      'array_ids': [17,
                                                    18,
                                                    19,
                                                    20,
                                                    21,
                                                    86,
                                                    247,
                                                    253,
                                                    254,
                                                    278,
                                                    279,
                                                    336,
                                                    337,
                                                    366,
                                                    367],
                                      'census': [1, 9, 150, 141, 126, 3, 129, 8, 12],
                                      'convolve': [123,
                                                   16,
                                                   [[85, 'uv', 'vec2', 'in'],
                                                    [86, 'kernel', 'float[9]', 'in'],
                                                    [87, 'divide', 'bool', 'in']]],
                                      'main': [131, 12],
                                      'dispatch': [122, 1],
                                      'loop': [[250, 9, 18]],
                                      'reach': ['bicubicValue',
                                                'blendBicubic',
                                                'blendLinearOrCosine',
                                                'catmullRom3',
                                                'catmullRom3x3Value',
                                                'catmullRom4',
                                                'catmullRom4x4Value',
                                                'circles',
                                                'constant',
                                                'convolutionKernel',
                                                'convolve',
                                                'derivatives',
                                                'desaturate',
                                                'diamonds',
                                                'getMetric',
                                                'hsv2rgb',
                                                'kaleidoscope',
                                                'loadKernels',
                                                'main',
                                                'map',
                                                'mod289_2',
                                                'mod289_3',
                                                'offset',
                                                'outline',
                                                'pcg',
                                                'periodicFunction',
                                                'permute3',
                                                'pixellate',
                                                'positiveModulo',
                                                'posterize',
                                                'quadratic3',
                                                'quadratic3x3Value',
                                                'randomFromLatticeWithOffset',
                                                'rgb2hsv',
                                                'rings',
                                                'shadow',
                                                'shape',
                                                'simplexValue',
                                                'sineNoise',
                                                'sobel',
                                                'value'],
                                      'local_calls': [['derivatives', 253, 'deriv_x'],
                                                      ['derivatives', 254, 'deriv_y'],
                                                      ['outline', 278, 'sobel_x'],
                                                      ['outline', 279, 'sobel_y'],
                                                      ['shadow', 336, 'sobel_x'],
                                                      ['shadow', 337, 'sobel_y'],
                                                      ['sobel', 366, 'sobel_x'],
                                                      ['sobel', 367, 'sobel_y']],
                                      'global_calls': [['convolutionKernel', 19, 'blur'],
                                                       ['convolutionKernel', 21, 'edge2'],
                                                       ['convolutionKernel', 17, 'emboss'],
                                                       ['convolutionKernel', 18, 'sharpen']]},
 'classicNoisedeck/effects:effects': {'raw': 'ed942954001dc94c191bd617c462e63d68bd68e3e3d4545c8863b7228f64879d',
                                      'norm': '70fa6a908c13da4f765d9cbb7be477dd2ceb2e2b176e65c92256e8bf29e9f8a6',
                                      'functions': '16ee1106d866b70c2845df862d89df2a6eade8e396451922704b56d174529c44',
                                      'interface': 'fd5a54eab9c2b3e9e6970949c3e0e9e99ecb7787a87321596a92a05ad87a77fb',
                                      'whole': '9aaf87731d82811a7b6d100c7605f92a9586c0fe76cbcaf567d6b2653e19540e',
                                      'defines': [['EFFECT', 'str', 'int'], ['FLIP', 'str', 'int']],
                                      'bindings': ['EFFECT:int',
                                                   'FLIP:int',
                                                   'inputTex:sampler2D',
                                                   'resolution:vec2',
                                                   'tileOffset:vec2',
                                                   'fullResolution:vec2',
                                                   'invFullResolution:vec2',
                                                   'aspectInv:float',
                                                   'renderScale:float',
                                                   'time:float',
                                                   'effectAmt:float',
                                                   'scaleAmt:float',
                                                   'rotation:float',
                                                   'offsetX:float',
                                                   'offsetY:float',
                                                   'intensity:float',
                                                   'saturation:float'],
                                      'array_ids': [19,
                                                    20,
                                                    21,
                                                    22,
                                                    23,
                                                    24,
                                                    25,
                                                    46,
                                                    155,
                                                    161,
                                                    162,
                                                    190,
                                                    191,
                                                    220,
                                                    221,
                                                    228,
                                                    229,
                                                    241],
                                      'census': [1, 10, 174, 164, 144, 3, 149, 8, 15],
                                      'convolve': [74,
                                                   16,
                                                   [[45, 'uv', 'vec2', 'in'],
                                                    [46, 'kernel', 'float[9]', 'in'],
                                                    [47, 'divide', 'bool', 'in']]],
                                      'main': [80, 29],
                                      'dispatch': [73, 1],
                                      'loop': [[158, 9, 82]],
                                      'reach': ['bloom',
                                                'brightnessContrast',
                                                'cga',
                                                'convolutionEffect',
                                                'convolve',
                                                'derivatives',
                                                'desaturate',
                                                'hsv2rgb',
                                                'loadKernels',
                                                'main',
                                                'map',
                                                'offsets',
                                                'outline',
                                                'pcg',
                                                'periodicFunction',
                                                'pixellate',
                                                'posterize',
                                                'prng',
                                                'rgb2hsv',
                                                'rotate2D',
                                                'saturate',
                                                'shadow',
                                                'sobel',
                                                'subpixel',
                                                'zoomBlur'],
                                      'local_calls': [['derivatives', 161, 'deriv_x'],
                                                      ['derivatives', 162, 'deriv_y'],
                                                      ['outline', 190, 'sobel_x'],
                                                      ['outline', 191, 'sobel_y'],
                                                      ['shadow', 220, 'sobel_x'],
                                                      ['shadow', 221, 'sobel_y'],
                                                      ['sobel', 228, 'sobel_x'],
                                                      ['sobel', 229, 'sobel_y']],
                                      'global_calls': [['convolutionEffect', 21, 'blur'],
                                                       ['convolutionEffect', 23, 'edge2'],
                                                       ['convolutionEffect', 19, 'emboss'],
                                                       ['convolutionEffect', 20, 'sharpen'],
                                                       ['convolutionEffect', 23, 'edge2'],
                                                       ['convolutionEffect', 25, 'sharpenBlur'],
                                                       ['convolutionEffect', 24, 'edge3']]}}

_LOCAL_BODY_LENGTHS = {'derivatives': 25, 'sobel': 25,
                       'outline': 26, 'shadow': 29}
_LOCAL_VALUES = {
    'deriv_x': (0.0, 0.0, 0.0, 0.0, 1.0, -1.0, 0.0, 0.0, 0.0),
    'deriv_y': (0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0),
    'sobel_x': base._SOBEL_X,
    'sobel_y': base._SOBEL_Y,
}


CURRENT_EFFECTS_SHA256 = 'ed942954001dc94c191bd617c462e63d68bd68e3e3d4545c8863b7228f64879d'
CURRENT_EFFECTS_LOCK = {**LOCKS[base.EFFECTS_KEY]}


def row_for(program: TypedProgram):
    if (program.key == base.EFFECTS_KEY
            and hashlib.sha256(program.raw_source.encode()).hexdigest()
            == CURRENT_EFFECTS_SHA256):
        return CURRENT_EFFECTS_LOCK
    return LOCKS.get(program.key)


def is_dynamic(program: TypedProgram) -> bool:
    row = row_for(program)
    return row is not None and tuple(
        (item.name, item.kind, item.canonical_value)
        for item in program.preprocessor_defines) == tuple(
            tuple(item) for item in row['defines'])


def source_provenance_error(program: TypedProgram,
                            source_hash: str | None) -> str | None:
    row = row_for(program)
    if row is None:
        return None
    if not is_dynamic(program):
        return 'dynamic Kernel9 define contract mismatch'
    if (source_hash != row['raw']
            or hashlib.sha256(program.raw_source.encode()).hexdigest() != row['raw']
            or hashlib.sha256(program.source.encode()).hexdigest() != row['norm']):
        return 'dynamic Kernel9 source provenance mismatch'
    return None


def _effects_current_tile_route(program: TypedProgram) -> bool:
    """Authenticate the current zoomBlur tile budget and sample coordinate."""
    matches = tuple(function for function in program.functions
                    if function.name == 'zoomBlur' and function.body)
    if len(matches) != 1 or matches[0].signature.id != 96 or len(matches[0].body) != 12:
        return False
    loop = matches[0].body[5]
    if (loop.kind != 'for' or len(loop.children) != 2
            or loop.children[1].kind != 'block'
            or len(loop.children[1].children) != 11):
        return False
    body = loop.children[1].children
    branch, sample_statement = body[7], body[8]
    if (branch.kind != 'if' or len(branch.expressions) != 1
            or len(branch.children) != 1
            or branch.children[0].kind != 'block'
            or len(branch.children[0].children) != 2
            or sample_statement.kind != 'decl'
            or len(sample_statement.expressions) != 1):
        return False
    condition = branch.expressions[0]
    budget_statement, clamp_statement = branch.children[0].children
    if (budget_statement.kind != 'decl' or len(budget_statement.expressions) != 1
            or clamp_statement.kind != 'expr' or len(clamp_statement.expressions) != 1):
        return False
    budget = budget_statement.expressions[0]
    clamp = clamp_statement.expressions[0]
    sample = sample_statement.expressions[0]
    if (budget.kind != 'declaration' or budget.symbol_id != 250
            or budget.symbol is None or budget.symbol.name != 'tapBudget'
            or clamp.kind != 'assign' or clamp.operator != '='
            or len(clamp.children) != 2
            or clamp.children[0].kind != 'id'
            or clamp.children[0].symbol_id != 249
            or sample.kind != 'declaration' or sample.symbol_id != 251
            or sample.symbol is None or sample.symbol.name != 'tex'):
        return False
    return (base._sha(condition)
            == '7258b7f64b3d2c394bcce105f4d061a2b65eed7c9aa7ab2ee4612fd388994bb6'
            and base._sha(budget)
            == 'edf724312c1f3909e535b768a0c619998963b9220fa1f827d98632936f3a8181'
            and base._sha(clamp)
            == '48b8f0e22276ae216a5f3fc329dfe4cf7287b9c7d634dcd41f7e619e60a194fc'
            and base._sha(sample)
            == '83ad635fae9e82d2157796c57841c722c8bde6d7c1b2208246aef1a656328979')


def prove(program: TypedProgram) -> FixedArrayInParameterProof | None:
    row = row_for(program)
    if row is None or not is_dynamic(program):
        return None
    if (source_provenance_error(program, row['raw']) is not None
            or base._sha(program.functions) != row['functions']
            or base._interface_fingerprint(program) != row['interface']
            or base._whole_program_fingerprint(program) != row['whole']
            or program.body_status != 'analyzed'
            or program.fixed_nine_table_proof is not None
            or program.fixed_grid_counter_store_proof is not None
            or program.structs or program.uniform_blocks
            or program.resources.samplers != ('inputTex',)
            or program.resources.outputs != ('fragColor',)
            or not program.resources.uses_texture
            or program.resources.uses_derivatives):
        return None
    if (row is CURRENT_EFFECTS_LOCK
            and not _effects_current_tile_route(program)):
        return None
    bindings = tuple(f'{decl.symbol.name}:{decl.type.display()}'
                     for decl in program.declarations
                     if decl.symbol.storage == 'uniform')
    if (bindings != tuple(row['bindings'])
            or program.resources.uniforms != tuple(x.split(':')[0]
                                                   for x in row['bindings'])):
        return None
    convolve_id, body_count, parameters = row['convolve']
    main_id, main_body_count = row['main']
    dispatch_id, dispatch_body_count = row['dispatch']
    dispatch_name = ('convolutionEffect' if program.key == base.EFFECTS_KEY
                     else 'convolutionKernel')
    convolve = base._definition(program, convolve_id, 'convolve', body_count)
    main = base._definition(program, main_id, 'main', main_body_count)
    dispatch = base._definition(program, dispatch_id, dispatch_name,
                                dispatch_body_count)
    if convolve is None or main is None or dispatch is None:
        return None
    if (convolve.return_type.display() != 'vec3'
            or tuple((x.id, x.name, x.type.display(), x.direction)
                     for x in convolve.parameters)
            != tuple(tuple(x) for x in parameters)):
        return None
    loop = convolve.body[13]
    induction, trip_count, charge = row['loop'][0]
    if (loop.kind != 'for' or loop.loop_proof is None
            or loop.loop_proof.induction_symbol_id != induction
            or loop.loop_proof.trip_count != trip_count
            or loop.loop_proof.entrypoint_charge != charge
            or loop.loop_proof.bound_value != 9
            or loop.loop_proof.start_value != 0
            or loop.loop_proof.comparison != '<'
            or loop.loop_proof.update != '++'
            or loop.loop_proof.lexical_product != 9
            or len(loop.children) != 2 or len(loop.expressions) != 2):
        return None
    initializer, condition, update = loop.children[0], *loop.expressions
    if (initializer.kind != 'decl' or len(initializer.expressions) != 1
            or initializer.expressions[0].kind != 'declaration'
            or initializer.expressions[0].symbol_id != induction
            or len(initializer.expressions[0].children) != 1
            or not base._literal_int(initializer.expressions[0].children[0], 0)
            or condition.kind != 'binary' or condition.operator != '<'
            or len(condition.children) != 2
            or condition.children[0].kind != 'id'
            or condition.children[0].symbol_id != induction
            or not base._literal_int(condition.children[1], 9)
            or update.kind != 'post' or update.operator != '++'
            or len(update.children) != 1
            or update.children[0].kind != 'id'
            or update.children[0].symbol_id != induction):
        return None
    offset_id = {base.CELLREFRACT_KEY: 103, base.KALEIDO_KEY: 247,
                 base.EFFECTS_KEY: 155,
                 "filter/cellRefract:cellRefract": 135,
                 "filter/kaleido:kaleido": 274}[program.key]
    offset = base._cellrefract_offset_table(
        convolve, owner_signature_id=convolve_id, symbol_id=offset_id,
        steps_id=offset_id - 1, induction_id=induction)
    if offset is None:
        return None
    local_tables = []
    local_calls = []
    for owner_name, symbol_id, role in row['local_calls']:
        owner = next((f for f in program.functions
                      if f.name == owner_name and f.body), None)
        if (owner is None or len(owner.body) != _LOCAL_BODY_LENGTHS[owner_name]):
            return None
        call_index = 21 if role.endswith('_x') else 22
        result = base._cellrefract_caller_table(
            program, owner, symbol_id, role, call_index,
            _LOCAL_VALUES[role], convolve_signature_id=convolve_id)
        if result is None:
            return None
        table, call = result
        local_tables.append(table)
        local_calls.append(call)
    all_calls = tuple((function.name, node)
                      for function in program.functions for statement in function.body
                      for node in base._walk_statement(statement)
                      if isinstance(node, TypedExpression) and node.kind == 'call'
                      and node.callee == 'convolve')
    observed = tuple((owner, node.children[1].symbol_id,
                      node.children[1].symbol.name,
                      node.children[1].symbol.storage)
                     for owner, node in all_calls
                     if len(node.children) == 3
                     and node.children[1].kind == 'id'
                     and node.children[1].symbol is not None)
    expected = (tuple((*item, 'global') for item in row['global_calls'])
                + tuple((*item, 'local') for item in row['local_calls']))
    if len(observed) != len(all_calls) or observed != expected:
        return None
    if any(node.signature_id != convolve_id
           or node.children[1].type.display() != 'float[9]'
           or node.children[0].type.display() != 'vec2'
           or node.children[2].type.display() != 'bool'
           for _, node in all_calls):
        return None
    try:
        global_reads = dynamic_array_reads_profile.authenticate(
            program, row['raw'])
    except ValueError:
        return None
    global_call_args = tuple(node.children[1] for owner, node in all_calls
                             if owner == dispatch_name)
    if (len(global_reads) != len(global_call_args)
            or any(read is not arg
                   for read, arg in zip(global_reads, global_call_args))):
        return None
    if (len(dispatch.body) != 1 or dispatch.body[0].kind != 'if'
            or base._cellrefract_reachable_names(program, main_id)
            != tuple(row['reach'])):
        return None
    parameter_id = parameters[1][0]
    parameter_reads = tuple(node.span for statement in convolve.body
        for node in base._walk_statement(statement)
        if isinstance(node, TypedExpression) and node.kind == 'index'
        and len(node.children) == 2 and node.children[0].kind == 'id'
        and node.children[0].symbol_id == parameter_id
        and node.children[1].kind == 'id'
        and node.children[1].symbol_id == induction)
    parameter_references = tuple(node for statement in convolve.body
        for node in base._walk_statement(statement)
        if isinstance(node, TypedExpression) and node.kind == 'id'
        and node.symbol_id == parameter_id)
    if len(parameter_reads) != 2 or len(parameter_references) != 2:
        return None
    array_ids = frozenset(row['array_ids'])
    census = base._array_census(program, array_ids, induction,
                                tuple(local_calls))
    if (tuple(len(values) for values in census) != tuple(row['census'])
            or {item.symbol_id for item in census[2]
                if item.symbol_id is not None} != array_ids
            or {item.symbol_id for item in census[3]} != array_ids):
        return None
    parameter = FixedArrayParameterProof(
        owner_signature_id=convolve_id, parameter_ordinal=1,
        symbol_id=parameter_id, symbol_name='kernel', array_type='float[9]',
        element_type='float', extent=9, direction='in',
        native_abi='const Kernel9&', induction_read_spans=parameter_reads,
        reads_per_iteration=2,
        direct_call_spans=tuple(node.span for _, node in all_calls),
        direct_argument_spans=tuple(node.children[1].span for _, node in all_calls))
    return FixedArrayInParameterProof(
        proof_kind=base.CAPABILITY, source_profile='dynamic-kernel9-live-v1',
        raw_source_sha256=row['raw'], normalized_source_sha256=row['norm'],
        canonical_factory_sha256=base.PROFILES[program.key].canonical_factory_sha256,
        define_contract=program.preprocessor_defines,
        binding_signature=bindings, compatibility_sites=(),
        kernel_alias='Kernel9', offsets_alias='Offsets9',
        caller_tables=tuple(local_tables), parameter=parameter,
        offset_table=offset, convolve_loop_span=loop.span,
        induction_symbol_id=induction, loop_trip_count=9,
        lexical_product=9, entrypoint_charge=charge,
        main_signature_id=main_id, mode_one_span=dispatch.body[0].span,
        main_derivative_call_spans=(),
        array_parameter_count=len(census[0]),
        array_declaration_count=len(census[1]),
        array_typed_expression_count=len(census[2]),
        array_identifier_reference_count=len(census[3]),
        literal_store_count=len(census[4]),
        induction_read_count=len(census[5]),
        index_expression_count=len(census[6]),
        whole_array_argument_count=len(census[7]),
        array_call_count=len(census[8]),
        no_alias_copy_escape_return_or_post_call_use=True,
        complete_initialization_dominates_reads=True,
        caller_tables_never_simultaneously_live=False,
        parameter_read_only_and_synchronous=True,
        mode_zero_array_free=False,
        raw_simultaneous_payload_bytes=(144 + (252 if program.key == base.EFFECTS_KEY
                                           else 180)),
        interface_sha256=row['interface'], typed_ir_sha256=row['functions'],
        whole_program_sha256=row['whole'])

KALEIDO_OFFSET_ARMS = (10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110,
                       120, 200, 210, 300, 310, 320, 330, 340, 350,
                       360, 370, 380, 400, 410)
KALEIDO_OFFSET_FUNCTION_SHA256 = (
    '13ad36d336a241a92bb8ed9e5e7bcbbc8469cc38a5ba295b5c8f72fa4c65f54e')


def authenticate_kaleido_offset_terminal(program: TypedProgram,
                                         source_hash: str | None):
    """Prove the exact live LOOP_OFFSET chain can fall through without a return."""
    current = program.key == "filter/kaleido:kaleido"
    if ((not current and program.key != base.KALEIDO_KEY)
            or source_provenance_error(program, source_hash) is not None
            or prove(program) is None):
        raise ValueError('dynamic Kaleido source/tree proof mismatch')
    candidates = tuple(function for function in program.functions
                       if function.name == 'offset' and function.body)
    identity = 163 if current else 135
    expected = ("095d595e95afbac72d4dc7cc5a814ba01d098c4cd4662b33f1ef13afa17a5c35"
                if current else KALEIDO_OFFSET_FUNCTION_SHA256)
    if (len(candidates) != 1 or candidates[0].id != identity
            or candidates[0].signature.id != identity
            or candidates[0].return_type.display() != 'float'
            or len(candidates[0].body) != 1
            or base._sha(candidates[0]) != expected):
        raise ValueError('dynamic Kaleido offset function identity mismatch')
    function = candidates[0]
    branch = function.body[0]
    for ordinal, value in enumerate(KALEIDO_OFFSET_ARMS):
        if (branch.kind != 'if' or len(branch.expressions) != 1
                or len(branch.children) != (1 if ordinal == 24 else 2)):
            raise ValueError('dynamic Kaleido offset branch shape mismatch')
        condition = branch.expressions[0]
        if (condition.kind != 'binary' or condition.operator != '=='
                or len(condition.children) != 2
                or condition.children[0].kind != 'id'
                or condition.children[0].symbol_id != 3
                or condition.children[0].symbol.name != 'LOOP_OFFSET'
                or condition.children[1].kind != 'literal'
                or condition.children[1].literal_value != value):
            raise ValueError('dynamic Kaleido offset branch value mismatch')
        taken = branch.children[0]
        if (taken.kind != 'block' or len(taken.children) != 1
                or taken.children[0].kind != 'return'
                or len(taken.children[0].expressions) != 1):
            raise ValueError('dynamic Kaleido offset return mismatch')
        if ordinal < 24:
            branch = branch.children[1]
    return function


EFFECTS_SUBPIXEL_FUNCTION_SHA256 = (
    'fe6384b19151d8405849654f8f14814af24d3f1210154bafbc277905580b40d6')


def authenticate_effects_subpixel_value_copy(program: TypedProgram,
                                             source_hash: str | None
                                             ) -> TypedExpression:
    """Prove CPU9f3 copies subpixel's orig vector before color is changed."""
    if (program.key != base.EFFECTS_KEY
            or source_provenance_error(program, source_hash) is not None
            or prove(program) is None):
        raise ValueError('dynamic Effects source/tree proof mismatch')
    candidates = tuple(function for function in program.functions
                       if function.name == 'subpixel' and function.body)
    if (len(candidates) != 1 or candidates[0].signature.id != 95
            or base._sha(candidates[0]) != (
                'a14f87ef94ea9ea27bb7efbc9fa98933f732433d4f8caad3bd910b8985bbd100' if source_hash == CURRENT_EFFECTS_SHA256
                else EFFECTS_SUBPIXEL_FUNCTION_SHA256)):
        raise ValueError('dynamic Effects subpixel function identity mismatch')
    declarations = tuple(expression for statement in candidates[0].body
                         for expression in statement.expressions
                         if expression.kind == 'declaration'
                         and expression.symbol is not None
                         and expression.symbol.name == 'color')
    if (len(declarations) != 1
            or declarations[0].symbol_id != 234
            or declarations[0].type.display() != 'vec3'
            or len(declarations[0].children) != 1
            or declarations[0].children[0].kind != 'id'
            or declarations[0].children[0].symbol_id != 233
            or declarations[0].children[0].symbol.name != 'orig'):
        raise ValueError('dynamic Effects subpixel copy site mismatch')
    return declarations[0]
