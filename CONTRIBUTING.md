# Contributing

- Open an issue before larger changes.
- Use Conventional Commit messages (`feat:`, `fix:`, `docs:`, `refactor:`, `test:`, `chore:`).
- The component must not depend on the application: no includes from the host project, integration only through `include/`.
- Run the host tests before sending a change: `run.sh`, `run_proto.sh` and `run_ac.sh` in `host_test/`. Add a test for new logic that does not need hardware. `UPDATE=1 sh host_test/run.sh` writes new golden files: check their diff.
- Build the example: `cd examples/basic && idf.py set-target esp32s3 && idf.py build` (and `esp32`).
- Topics, commands and JSON formats are a contract: a change needs an update of [docs/IR_INTERFACES.md](docs/IR_INTERFACES.md).
- Describe changes that users notice in [CHANGELOG.md](CHANGELOG.md) under `[Unreleased]`.
- Contributions are licensed under the component license (GPL-3.0).
