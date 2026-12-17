# VSS Build (Flagship Application 3)

Config-driven build and task automation utility written in VSS.

## Features
- Parses `tasks.json` task graphs with `depends_on` DAG resolution and cycle detection.
- Executes external commands via `process.spawn` + `process.wait` with exit-code checking and per-task timing.

## Run
```sh
cd examples/flagship/vss_build
vss run vss_build.vss
```
