# JT-4000 custom firmware SDK. Apps are the folders in sdk/examples.
# Needs: arm-none-eabi-gcc, uv; ffmpeg for videos; the `speak` command to change word banks;
# bun and zig for the web flasher.

uv := "uv"
panel := "uv run --with pygame-ce --with sounddevice --with numpy tools/panel.py"
stock_image := "firmware/JT-4000_INTFLASH_CRY_V115.bin"
stock_m_image := "firmware/JT-4000M_INTFLASH_V116_CRY.bin"

# List recipes
default:
    @just --list

# === Firmware ===

# List apps
[group('firmware')]
apps:
    @ls sdk/examples

# Build an app
[group('firmware')]
build app="hello":
    make -C sdk APP={{ app }}

# Build and flash an app
[group('firmware')]
flash app:
    make -C sdk APP={{ app }} flash

# New app from hello
[group('firmware')]
new app:
    make -C sdk APP={{ app }} new

# Flash stock firmware (JT-4000 Micro)
[group('firmware')]
stock:
    test -f {{ stock_image }} || {{ uv }} run tools/fwfetch.py
    {{ uv }} run tools/flash.py flash {{ stock_image }}

# Flash stock firmware (JT-4000M)
[group('firmware')]
stock-m:
    test -f {{ stock_m_image }} || {{ uv }} run tools/fwfetch.py --m
    {{ uv }} run tools/flash.py flash {{ stock_m_image }}

# Download stock firmware
[group('firmware')]
fetch *args:
    {{ uv }} run tools/fwfetch.py {{ args }}

# Remove build output
[group('firmware')]
clean:
    make -C sdk clean

# === Preview ===

# Run an app in the synth window
[group('preview')]
host app *args:
    {{ panel }} {{ app }} {{ args }}

# Screenshot an app
[group('preview')]
shot app ms="3000" *args:
    {{ panel }} {{ app }} --ms {{ ms }} {{ args }}

# Record a video of an app
[group('preview')]
video app ms="8000" out="demo.mp4" *args:
    {{ panel }} {{ app }} --ms {{ ms }} --video {{ out }} {{ args }}

# Run the ARM binary in the simulator
[group('preview')]
sim app="hello" *args:
    make -C sdk APP={{ app }}
    {{ uv }} run --with unicorn tools/emu.py sdk/build/{{ app }}/{{ app }}.bin {{ args }}

# === Web flasher ===

# Collect the firmware the web flasher serves into web/firmware
[group('web')]
web-build *args:
    {{ uv }} run web/build.py {{ args }}

# Build and serve the web flasher on localhost:8000 (Web Serial needs https or localhost)
[group('web')]
web: web-build
    bunx serve web -l 8000

# Build and deploy the web flasher to Vercel (production)
[group('web')]
web-deploy: web-build
    cd web && vercel deploy --prod --yes

# === Words ===

# Rebuild an app's word bank
[group('words')]
words app *args:
    {{ uv }} run --with numpy tools/lpcwords.py --list sdk/examples/{{ app }}/words.txt --out sdk/examples/{{ app }}/words.h {{ args }}

# MIDI files to trance riffs
[group('words')]
riffs *args:
    {{ uv }} run --with mido tools/riff.py {{ args }}

# === QA ===

# Build every app, both targets
[group('qa')]
build-all:
    for app in $(ls sdk/examples); do make -s -C sdk APP=$app && make -s -C sdk APP=$app host || exit 1; done

# Lint, no changes
[group('qa')]
lint:
    {{ uv }} run ruff check .
    {{ uv }} run ruff format --check .

# Format Python
[group('qa')]
format:
    {{ uv }} run ruff format .
    {{ uv }} run ruff check --fix .

# Lint and build all
[group('qa')]
check: lint build-all
