# Builds incant-engine, the program behind the Incant editor, with cargo. The engine has no third-party crates, so
# nothing is downloaded.
project('incant-editor', license: 'MIT', meson_version: '>=1.1')

cargo = find_program('cargo', native: true, version: '>=1.85')
python = find_program('python3', native: true)

# Cargo's depfile lists the Rust sources; the manifests are named here.
incant_engine = custom_target('incant-engine',
  input: files('cargo_build.py', 'Cargo.toml'),
  output: 'incant-engine',
  depfile: 'incant-engine.d',
  depend_files: files('Cargo.lock', 'crates/incant-core/Cargo.toml', 'crates/incant-engine/Cargo.toml'),
  command: [python, '@INPUT0@', cargo, '@INPUT1@', meson.current_build_dir() / 'target', '@OUTPUT@', '@DEPFILE@'],
  install: true,
  install_dir: get_option('libexecdir') / 'luciole',
  install_mode: 'rwxr-xr-x',
)
