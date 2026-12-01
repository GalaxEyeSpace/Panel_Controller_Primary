# Panel_Controller_Primary

Zephyr RTOS firmware for the **ATSAMV71-XULT** (SAM V71 Xplained Ultra) board.

- Zephyr: **v4.5.0** (pinned in `west.yml`)
- Zephyr SDK: **1.0.1** (ARM toolchain `arm-zephyr-eabi`)
- Board target: `sam_v71_xult/samv71q21b` (use `sam_v71_xult/samv71q21` for rev A silicon)

## Repository layout

```
west.yml          West manifest: fetches Zephyr + SAM V71 modules
app/              Zephyr application (CMakeLists.txt, prj.conf, src/)
.vscode/          VS Code build/flash tasks, debug and IntelliSense configs
```

## Workspace setup (one time)

```bash
mkdir zephyrproject && cd zephyrproject
python3 -m venv .venv && source .venv/bin/activate
pip install west

git clone <this-repo-url> Panel_Controller_Primary
west init -l Panel_Controller_Primary
west update
west zephyr-export
pip install -r zephyr/scripts/requirements.txt

cd zephyr && west sdk install -t arm-zephyr-eabi && cd ..
```

## Build and flash

From `zephyrproject/Panel_Controller_Primary`:

```bash
west build -b sam_v71_xult/samv71q21b app -d build -p auto
west flash -d build
```

Serial console: EDBG virtual COM port (e.g. `/dev/ttyACM0`), 115200 8N1.

## VS Code

Open the `Panel_Controller_Primary` folder from a terminal where the venv is
active (`source ../.venv/bin/activate && code .`) and install the recommended
extensions when prompted.

- `Ctrl+Shift+B` – West Build
- Terminal > Run Task – West Flash / Menuconfig / pristine build
- F5 – Debug (Cortex-Debug + OpenOCD over EDBG). Adjust `gdbPath` in
  `.vscode/launch.json` if your SDK is not at `~/zephyr-sdk-1.0.1`.
