# Headless benchmark drivers; built only with -Dbenchmarks=true and never installed.
executable('luciole-listing-bench',
  'listing_bench.cpp',
  include_directories: src_inc,
  dependencies: [browser_dep, event_loop_dep, noctalia_ui_dep, gio],
)
executable('luciole-transfer-bench',
  'transfer_bench.cpp',
  include_directories: src_inc,
  dependencies: [operations_dep, event_loop_dep, noctalia_ui_dep, gio],
)
executable('luciole-folder-totals-bench',
  'folder_totals_bench.cpp',
  include_directories: src_inc,
  dependencies: [fs_dep, gio],
)
executable('luciole-disk-usage-bench',
  'disk_usage_bench.cpp',
  include_directories: src_inc,
  dependencies: [fs_dep, gio],
)
executable('luciole-walker-limit-bench',
  'walker_limit_bench.cpp',
  include_directories: src_inc,
  dependencies: [fs_dep, gio],
)
executable('luciole-subtree-measure-bench',
  'subtree_measure_bench.cpp',
  include_directories: src_inc,
  dependencies: [fs_dep, gio],
)
executable('luciole-text-highlighter-bench',
  'text_highlighter_bench.cpp',
  include_directories: src_inc,
  dependencies: [thumbnails_dep, imaging_dep, noctalia_ui_dep, gio],
)
executable('luciole-pass-bench',
  'pass_bench.cpp',
  include_directories: src_inc,
  dependencies: [browser_dep, event_loop_dep, noctalia_ui_dep, gio],
)
if media_playback
  executable('luciole-bink2-bench',
    'bink2_bench.cpp',
    'bink2_bench_play.cpp',
    include_directories: src_inc,
    dependencies: [media_dep],
  )
endif
