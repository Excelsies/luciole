# Builds incant-engine, the program behind the Incant editor, with cargo. The engine has no third-party crates, so
# nothing is downloaded.
project('incant-editor', license: 'MIT', meson_version: '>=1.1')

cargo = find_program('cargo', native: true, version: '>=1.88')
python = find_program('python3', native: true)
# A folder of its own: the notices name the license beside them LICENSE.
licenses = get_option('datadir') / 'licenses/luciole/incant-editor'

# Cargo's depfile lists the Rust sources; the manifests are named here.
incant_engine = custom_target('incant-engine',
  input: files('cargo_build.py', 'Cargo.toml'),
  output: ['incant-engine', 'THIRD-PARTY-NOTICES'],
  depfile: 'incant-engine.d',
  depend_files: files('Cargo.lock', 'crates/incant-core/Cargo.toml', 'crates/incant-engine/Cargo.toml'),
  command: [python, '@INPUT0@', cargo, '@INPUT1@', meson.current_build_dir() / 'target', '@OUTPUT0@', '@OUTPUT1@',
    '@DEPFILE@'],
  install: true,
  install_dir: [get_option('libexecdir') / 'luciole', licenses],
)

# The license goes with the program, as the notices do.
install_data('LICENSE', install_dir: licenses)
