# Pintos
Labs for undergraduate OS class (600.318) at Johns Hopkins. [Pintos](http://pintos-os.org) 
is a teaching operating system for x86, challenging but not overwhelming, small
but realistic enough to understand OS in depth (it can run x86 machine and simulators 
including QEMU, Bochs and VMWare Player!). The main source code, documentation and assignments 
are developed by Ben Pfaff and others from Stanford (refer to its [LICENSE](src/LICENSE)).

The course instructor ([Ryan Huang](mailto:huang@cs.jhu.edu)) made some changes to the original
Pintos labs to tailor for his class. The upstream for this branch comes from 
[https://github.com/ryanphuang/PintosM](https://github.com/ryanphuang/PintosM). For students in the class, please
download the release version for this branch at https://github.com/jhu-cs318/pintos.git

## Web UI

This repository includes a local FastAPI web UI for Pintos Project 2 under `webui/`.
It is a developer tool around Pintos and does not change Pintos kernel C code.

### Install dependencies

```bash
cd webui/backend
python -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
```

### Start the UI

```bash
uvicorn app:app --reload --host 127.0.0.1 --port 8080
```

Open `http://127.0.0.1:8080` in your browser.

### Build and tests

Use the Build & Run screen to call `make` from `src/userprog`.
Use the Test Runner screen to run one selected `tests/userprog/...` test or all tests with `make check`.
Terminal Logs streams command output in real time and can be copied, downloaded, or cleared.

### Source and design document

Source Explorer reads files from this project only and blocks path traversal.
Design Document loads `DESIGN_DOC.md`.

### Troubleshooting

- `missing make`: install GNU Make.
- `missing perl`: install Perl, which Pintos tests require.
- `missing qemu/bochs`: install a supported Pintos simulator.
- `wrong working directory`: start the server from `webui/backend` inside this repository, and confirm `src/userprog/Makefile` exists.
- Keep the server bound to `127.0.0.1`; this UI is intended for local development, not public exposure.
