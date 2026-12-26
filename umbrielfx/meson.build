# umbrielfx is a hard fork of wlrfx/scenefx (MIT, see LICENSE), built as a
# static library rather than joined into the compositor's source lists: it is C
# compiled against wlroots' private struct layouts (-DWLR_PRIVATE=), and those
# flags must not leak into Umbriel's C++23 units.

cc = meson.get_compiler('c')

# dladdr, for the scene helper guard. Folded into libc since glibc 2.34.
umbrielfx_dl_dep = cc.find_library('dl', required: false)
umbrielfx_gbm_dep = dependency('gbm')
umbrielfx_vulkan_dep = dependency('vulkan')
umbrielfx_shaderc_dep = dependency('shaderc')
umbrielfx_math_dep = cc.find_library('m')
umbrielfx_rt_dep = cc.find_library('rt')

umbrielfx_sources = files(
  'render/color.c',
  'render/pixel_format.c',
  'render/fx_renderer/fx_framebuffer.c',
  'render/fx_renderer/fx_offscreen_buffers.c',
  'render/fx_renderer/fx_pass.c',
  'render/fx_renderer/fx_renderer.c',
  'render/fx_renderer/fx_texture.c',
  'render/fx_renderer/effect_shader.c',
  'render/fx_renderer/tracy.c',
  'render/fx_renderer/util.c',
  'render/vk/vk_device.c',
  'render/vk/vk_image.c',
  'render/vk/vk_pipeline.c',
  'render/vk/vk_shaders.c',
  'types/fx/blur_data.c',
  'types/fx/clipped_region.c',
  'types/linux_drm_syncobj.c',
  'types/output/output.c',
  'types/scene/blur_damage.c',
  'types/scene/capture.c',
  'types/scene/capture_policy.c',
  'types/scene/clip.c',
  'types/scene/dim.c',
  'types/scene/drag_icon.c',
  'types/scene/effects.c',
  'types/scene/fx_nodes.c',
  'types/scene/layer_shell_v1.c',
  'types/scene/linked_node.c',
  'types/scene/output_color.c',
  'types/scene/output_effects.c',
  'types/scene/output_layout.c',
  'types/scene/presentation.c',
  'types/scene/render_animation.c',
  'types/scene/render_capture.c',
  'types/scene/render_fx_nodes.c',
  'types/scene/scene_guard.c',
  'types/scene/subsurface_tree.c',
  'types/scene/surface.c',
  'types/scene/update.c',
  'types/scene/wlr_scene.c',
  'types/scene/xdg_shell.c',
  'util/array.c',
  'util/env.c',
  'util/matrix.c',
  'util/time.c',
)

umbrielfx_deps = [
  libdrm_dep,
  pixman_dep,
  umbrielfx_dl_dep,
  umbrielfx_gbm_dep,
  umbrielfx_vulkan_dep,
  umbrielfx_shaderc_dep,
  umbrielfx_math_dep,
  umbrielfx_rt_dep,
  wayland_server_dep,
  wlroots_dep,
]

# ICC profile evaluation for client-supplied color management. The root
# project's option-gated lcms2 lookup decides this with the compositor's ICC
# path: without lcms2 the fallback rejects ICC profiles and leaves the
# parametric transforms.
if lcms2_dep.found()
  umbrielfx_deps += lcms2_dep
  umbrielfx_sources += files('render/color_lcms2.c')
else
  umbrielfx_sources += files('render/color_fallback.c')
endif

# wlroots' layer-shell header pulls in the generated server protocol header.
umbrielfx_sources += layer_shell_protocol_h

umbrielfx_little_endian = target_machine.endian() == 'little'

umbrielfx_c_args = [
  '-D_POSIX_C_SOURCE=200809L',
  '-DWLR_USE_UNSTABLE',
  '-DWLR_PRIVATE=',
  '-DWLR_LITTLE_ENDIAN=@0@'.format(umbrielfx_little_endian.to_int()),
  '-DWLR_BIG_ENDIAN=@0@'.format((not umbrielfx_little_endian).to_int()),
]

# Keep wlr_log's __FILE__ output relative to the source root rather than
# leaking the absolute build path.
umbrielfx_relative_dir = fs.relative_to(
  meson.current_source_dir(),
  meson.global_build_root(),
) + '/'
if cc.has_argument('-fmacro-prefix-map=/prefix/to/hide=')
  umbrielfx_c_args += '-fmacro-prefix-map=@0@='.format(umbrielfx_relative_dir)
else
  umbrielfx_c_args += '-D_WLR_REL_SRC_DIR="@0@"'.format(umbrielfx_relative_dir)
endif

umbrielfx_c_args += cc.get_supported_arguments([
  '-Wundef',
  '-Wlogical-op',
  '-Wmissing-include-dirs',
  '-Wold-style-definition',
  '-Wpointer-arith',
  '-Winit-self',
  '-Wstrict-prototypes',
  '-Wimplicit-fallthrough=2',
  '-Wendif-labels',
  '-Wstrict-aliasing=2',
  '-Woverflow',
  '-Wmissing-prototypes',
  '-Walloca',

  '-Wno-missing-braces',
  '-Wno-missing-field-initializers',
  '-Wno-unused-parameter',
])

# Without these, tracy.c and every TRACY_* call site compile away.
if tracy_dep.found()
  umbrielfx_deps += tracy_dep
  umbrielfx_c_args += ['-DTRACY_ENABLE', '-DTRACY_ON_DEMAND']
endif

# Embedded GLSL helper snippet used by runtime effect_shader.c.
umbrielfx_shader_embed = find_program(
  'render/fx_renderer/shaders/embed.sh',
  native: true,
)
umbrielfx_sources += custom_target(
  'corner_shape_glsl_src.h',
  command: [umbrielfx_shader_embed, 'corner_shape_glsl_src'],
  input: 'render/fx_renderer/shaders/vk/corner_shape.glsl',
  output: 'corner_shape_glsl_src.h',
  feed: true,
  capture: true,
)

# Vulkan 1.3 SPIR-V shaders compiled at build time via glslangValidator.
glslang = find_program('glslangValidator', native: true)
vk_shader_dir = 'render/fx_renderer/shaders/vk'

vk_spirv_specs = [
  ['vk_common_vert', 'common.vert', 'vert', []],
  ['vk_quad_frag', 'quad.frag', 'frag', ['-DCLIP=0']],
  ['vk_quad_clip_frag', 'quad.frag', 'frag', ['-DCLIP=1']],
  ['vk_quad_round_frag', 'quad_round.frag', 'frag', []],
  ['vk_border_frag', 'border.frag', 'frag', []],
  ['vk_quad_grad_frag', 'quad_grad.frag', 'frag', ['-DLEN=16']],
  ['vk_quad_grad_round_frag', 'quad_grad_round.frag', 'frag', ['-DLEN=16']],
  ['vk_output_frag', 'output.frag', 'frag', []],
  ['vk_box_shadow_frag', 'box_shadow.frag', 'frag', []],
  ['vk_blur1_frag', 'blur1.frag', 'frag', []],
  ['vk_effect_light_frag', 'effect_light.frag', 'frag', []],
  ['vk_blur2_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=0', '-DCOMPOSITE=0', '-DCORNERS=0']],
  ['vk_blur2_effects_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=1', '-DCOMPOSITE=0', '-DCORNERS=0']],
  ['vk_blur2_comp_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=0', '-DCOMPOSITE=1', '-DCORNERS=0']],
  ['vk_blur2_comp_corners_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=0', '-DCOMPOSITE=1', '-DCORNERS=1']],
  ['vk_blur2_effects_comp_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=1', '-DCOMPOSITE=1', '-DCORNERS=0']],
  ['vk_blur2_effects_comp_corners_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=1', '-DCOMPOSITE=1', '-DCORNERS=1']],
  ['vk_shell_blur_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=0', '-DCOMPOSITE=2', '-DCORNERS=0']],
  ['vk_shell_fill_frag', 'blur2.frag', 'frag', ['-DHAS_EFFECTS=0', '-DCOMPOSITE=3', '-DCORNERS=0']],
]

foreach src_id : [1, 2]
  foreach eff : [0, 1]
    foreach clamp : [0, 1]
      foreach ds : [0, 1]
        vk_spirv_specs += [[
          'vk_tex_s@0@_e@1@_c@2@_d@3@_frag'.format(src_id, eff, clamp, ds),
          'tex.frag',
          'frag',
          [
            '-DSOURCE=@0@'.format(src_id),
            '-DHAS_EFFECTS=@0@'.format(eff),
            '-DSAMPLE_CLAMP=@0@'.format(clamp),
            '-DDOWNSAMPLE=@0@'.format(ds),
          ],
        ]]
      endforeach
    endforeach
  endforeach
endforeach

vk_shader_includes = files(
  vk_shader_dir / 'icc_lut.frag',
  vk_shader_dir / 'corner_shape.glsl',
  vk_shader_dir / 'corner_alpha.frag',
  vk_shader_dir / 'gradient.frag',
  vk_shader_dir / 'box_shadow.glsl',
)

foreach spec : vk_spirv_specs
  spv_name = spec[0]
  umbrielfx_sources += custom_target(
    spv_name + '_spv.h',
    input: vk_shader_dir / spec[1],
    depend_files: vk_shader_includes,
    output: spv_name + '_spv.h',
    command: [
      glslang, '-V', '-S', spec[2],
      '--vn', spv_name + '_spv',
      '-o', '@OUTPUT@',
      '@INPUT@',
    ] + spec[3],
  )
endforeach

# Only `include` reaches the compositor. `internal` holds headers whose paths
# (`render/`, `types/`, `util/`) would otherwise sit at the root of every
# compositor translation unit's include path.
umbrielfx_inc = include_directories('include')
umbrielfx_internal_inc = include_directories('internal')

umbrielfx_lib = static_library(
  'umbrielfx',
  umbrielfx_sources,
  c_args: umbrielfx_c_args,
  dependencies: umbrielfx_deps,
  include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
  override_options: [
    'c_std=' + (meson.version().version_compare('>=1.4.0') ? 'c23,c11' : 'c11'),
  ],
  install: false,
)

# link_whole: the scene graph registers node type handlers and format tables
# through constructors and tables the compositor never names directly, so
# archive member pruning would drop them.
umbrielfx_dep = declare_dependency(
  link_whole: umbrielfx_lib,
  dependencies: umbrielfx_deps,
  include_directories: umbrielfx_inc,
)

if build_tests
  umbrielfx_vk_core_test = executable(
    'umbrielfx-vk-core-test',
    'tests/vk_core.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  test('vk-core', umbrielfx_vk_core_test, suite: 'umbrielfx')

  umbrielfx_hdr_capture_test = executable(
    'umbrielfx-hdr-capture-test',
    'tests/hdr_capture.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  test('hdr-sdr-capture', umbrielfx_hdr_capture_test, suite: 'umbrielfx')

  umbrielfx_color_test = executable(
    'umbrielfx-color-test',
    'tests/color.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  foreach case_name : [
    'blur-region-alignment',
    'shadow-fractional-alignment',
    'implicit-srgb-target',
    'scene-unset-primaries',
    'scene-custom-color',
    'scene-custom-white',
    'scene-custom-bt1886',
    'scene-scrgb-absolute-luminance',
    'scene-hdr-sdr-fallback',
    'hdr-white-point-math',
    'compose-lut-fold',
    'hdr-white-point',
    'sdr-white-point-alpha',
    'sdr-curve-consistency',
    'sdr-transfer-policy',
    'optimized-blur-sdr-curve',
    'optimized-blur-encoded-cache',
    'optimized-blur-size-change',
    'optimized-blur-copy-failure',
    'box-downsample-curves',
    'box-downsample-area',
    'gamma22-to-srgb',
    'pq-roundtrip',
    'bt2020-to-srgb',
    'scrgb-negative-channels',
    'fp16-blending',
    'fp16-blur',
    'fp16-blur-effects',
    'fp16-save-restore',
    'save-restore-region-edge',
    'sdr10-blur-buffer-format',
    'optimized-blur-format-cache',
    'shared-output-buffers',
    'output-lut-cache',
    'shared-sdr-capture',
    'shared-output-transform-transition',
    'shared-sdr-capture-lock',
    'shared-sdr-capture-storage-change',
    'capture-read-format',
    'framebuffer-texture-binding',
    'external-texture-sampler-units',
    'sdr-composition-selection',
    'sdr-composition-10bit-selection',
    'sdr-composition-alpha-copy',
  ]
    test(
      'color-' + case_name,
      umbrielfx_color_test,
      args: case_name,
      suite: 'umbrielfx',
    )
  endforeach

  umbrielfx_readback_test = executable(
    'umbrielfx-readback-test',
    'tests/readback.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  foreach case_name : ['linear-target', 'linear-shm-capture', 'full-format-avoids-readback']
    test('readback-' + case_name, umbrielfx_readback_test, args: case_name, suite: 'umbrielfx')
  endforeach

  umbrielfx_render_timer_test = executable(
    'umbrielfx-render-timer-test',
    'tests/render_timer.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  test('render-timer-duration-after-finish', umbrielfx_render_timer_test, suite: 'umbrielfx')

  umbrielfx_capture_pacing_test = executable(
    'umbrielfx-capture-pacing-test',
    'tests/capture_pacing.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )

  test(
    'capture-pacing',
    umbrielfx_capture_pacing_test,
    suite: 'umbrielfx',
  )

  umbrielfx_scale_hints_test = executable(
    'umbrielfx-scale-hints-test',
    'tests/scale_hints.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )

  test(
    'scale-hints',
    umbrielfx_scale_hints_test,
    suite: 'umbrielfx',
  )

  shell_composite_test = executable(
    'umbrielfx-shell-composite-test', 'tests/shell_composite.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  test('shell-composite', shell_composite_test, suite: 'umbrielfx')

  umbrielfx_effects_test = executable(
    'umbrielfx-effects-test',
    'tests/effects.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  foreach case_name : [
    'capture-scheduling',
    'repeat-frame',
    'repeat-frame-scratch',
    'kinds',
    'reads',
    'uniforms',
    'long-running-trig',
    'expand',
    'renderer-destroy',
    'persistent-scene',
    'occlusion',
    'background-clear',
    'fractional-geometry',
    'fractional-snapshot',
    'fractional-occlusion',
    'fractional-viewport',
    'continuous-sampling',
    'composite-window-slide',
    'continuous-border',
    'damage-confinement',
    'whole-box-invalidation',
    'kept-border-effect',
    'transient-policy',
    'margin-damage',
    'move-margin-damage',
    'offscreen-margin',
    'effect-bounds',
    'border-color-damage',
    'border-geometry',
    'blur-bounds',
    'border-geometry-tree',
    'border-light',
    'border-light-capture',
    'border-light-hdr-low-alpha',
    'border-light-lifecycle',
    'border-light-motion',
    'visible-in-box',
    'in-place',
    'damage-expansion',
    'capture-policy',
    'capture-policy-encoding',
    'capture-feedback',
    'freeze-history',
    'workspace-reveal',
    'in-place-feedback',
    'capture-composition',
    'capture-exclusion',
    'in-place-shape',
    'corner-shape',
    'output-effects',
    'audio-spectrum',
  ]
    test('effects-' + case_name, umbrielfx_effects_test, args: case_name, suite: 'umbrielfx')
  endforeach

  umbrielfx_perf_budget_test = executable(
    'umbrielfx-perf-budget-test',
    'tests/perf_budget.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
    build_by_default: false,
  )
  foreach case_name : [
    'scratch-pool-eviction',
    'scratch-large-working-set',
    'scratch-alternating-users',
    'persistent-cache-eviction',
    'update-batch',
  ]
    test('perf-budget-' + case_name, umbrielfx_perf_budget_test, args: case_name, suite: 'umbrielfx')
  endforeach

  # Renderer ownership and descriptor stability against a real GPU. It takes
  # DRM render nodes as arguments, so it is a tool run by `just gpu-test`
  # rather than a suite entry. Built by default so the warning gate compiles
  # it.
  executable(
    'umbrielfx-renderer-test',
    'tests/renderer.c',
    c_args: umbrielfx_c_args,
    dependencies: umbrielfx_deps,
    include_directories: [umbrielfx_inc, umbrielfx_internal_inc],
    link_with: umbrielfx_lib,
  )

  # umbrielfx's scene structs must extend wlroots' as a strict prefix. One source,
  # built against each header, proves the offsets still agree.
  umbrielfx_abi_probes = []
  foreach probe : [
    ['wlroots', '<wlr/types/wlr_scene.h>', [wlroots_dep]],
    ['umbrielfx', '<umbrielfx/types/wlr_scene.h>', [wlroots_dep, umbrielfx_dep]],
  ]
    umbrielfx_abi_probes += executable(
      'umbrielfx-abi-probe-' + probe[0],
      'tests/abi.c',
      c_args: umbrielfx_c_args + ['-DABI_PROBE_HEADER=' + probe[1]],
      dependencies: probe[2],
      build_by_default: false,
    )
  endforeach

  test(
    'scene-abi',
    find_program('tests/abi_compare.sh', native: true),
    args: umbrielfx_abi_probes,
    suite: 'umbrielfx',
  )
endif
