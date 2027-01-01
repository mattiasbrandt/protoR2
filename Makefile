# =============================================================================
# protoR2 — build facade
#
# Running bare `make` launches the interactive wizard (tools/deploy.py).
#
# Power-user named targets are listed below for scripted / CI use.
# All targets delegate to PlatformIO (pio) — no build logic lives here.
#
# Variables (CLI or user.mk):
#   make ota OTA_IP=192.168.4.1
#   make flash UPLOAD_PORT=/dev/ttyACM0   (required when two boards are attached)
#   make ota BUILD_ENV=artoo_esp32_profiler
#   make ota OTA_HOST_PORT=32000   (only if 32320 is taken; firewall it instead if you can)
# =============================================================================

OTA_IP      ?= artoo.local
BUILD_ENV   ?= artoo_esp32
OTA_TIMEOUT ?= 60
OTA_TRANSFER_TIMEOUT ?= 60

# Local (host) TCP port espota listens on for the device's OTA connect-back.
# Espota picks a random port by default; a default-deny inbound firewall then
# drops the device's connection and the failure surfaces as the misleading
# "[ERROR]: No response from device" — the device accepted the push fine, the
# host just never answered on the port it invited the device to use. Pinning
# one fixed port lets a single firewall rule allow it permanently instead of
# reopening a moving target on every OTA push. See docs/troubleshooting.md
# ("OTA fails with 'No response from device'") for the rule to add.
# Shared by every target that calls tools/ota_upload.py — both boards need it.
OTA_HOST_PORT ?= 32320

# ── USB upload port: resolved or refused, never assumed ───────────────────
# `UPLOAD_PORT ?= /dev/ttyUSB0` used to live above. On a one-board bench it was
# a harmless default; on a two-board bench it is a guess about *which board*.
# On 2026-09-03 it aimed an ESP32-P4 image at the artoo-esp32: PlatformIO logged
# "Looking for upload port... Auto-detected: /dev/ttyUSB0" and esptool refused
# with "This chip is ESP32, not ESP32-P4". The chip check was the only thing
# between a named port and the wrong board, and the artoo was left in the ROM
# download stub, off the network.
#
# Two faults, so two fixes, and both are needed:
#
#   1. tools/resolve_upload_port.py resolves the port or REFUSES with the list
#      of attached devices. It never picks one when more than one could be meant.
#
#   2. The result is exported as PLATFORMIO_UPLOAD_PORT, not just passed as
#      `--upload-port`. Measured the same day: make passed
#      `--upload-port /dev/ttyACM0` and PlatformIO auto-detected anyway, because
#      the upload runs as a nested re-invocation that a CLI flag does not survive.
#      The environment variable does. `--upload-port` is still passed, for the
#      paths where it is honoured and because it keeps the command self-describing.
RESOLVE_PORT = python3 tools/resolve_upload_port.py --origin '$(origin UPLOAD_PORT)'

# ── Toolchain isolation: artoo-esp32 vs ESP32-P4 ─────────────────────────────
# Both chip targets pin the same pioarduino platform, but each rebuilds the one
# framework-arduinoespressif32-libs package under its core dir for its own chip
# (custom_sdkconfig). pioarduino reinstalls that whole package whenever the
# project's sdkconfig.defaults stamp does not match the env being built, and the
# stamp's hash includes the chip (matching_custom_sdkconfig() and
# check_reinstall_frwrk() in builder/frameworks/arduino.py, 55.03.313). So a
# shared core dir means every switch between the targets deletes the other
# chip's rebuilt libs and rebuilds them — slow when serialized, and corrupting
# when two builds overlap.
#
# Each chip target therefore gets its own PLATFORMIO_CORE_DIR. The Makefile
# selects it from BUILD_ENV using the explicit P4_ENVS list below; it does not
# inspect platformio.ini to discover an env's chip target. Adding another P4
# Board Variant costs a config.h pin-map block, a platformio.ini env, and one
# P4_ENVS entry (ADR 0028).
#
#   make build                              -> artoo-esp32 core dir (default)
#   make build BUILD_ENV=firebeetle2        -> P4 core dir
#   make build BUILD_ENV=<new_p4_board>     -> P4 core dir after adding it to P4_ENVS
#
# Override either path in user.mk if you keep toolchains elsewhere.
PIO_CORE_DIR_ARTOO ?= $(HOME)/.platformio
PIO_CORE_DIR_P4    ?= $(HOME)/.platformio-p4

# Envs that target the ESP32-P4 chip, for PLATFORMIO_CORE_DIR selection.
# Read from build_budgets.json platforms registry (single source of truth).
P4_ENVS := $(shell python3 -c "import json; d=json.load(open('tools/build_budgets.json')); print(' '.join(d['platforms']['esp32p4'].get('envs', [])))")

ifeq ($(strip $(P4_ENVS)),)
$(error P4_ENVS is empty: could not read platforms.esp32p4.envs from tools/build_budgets.json)
endif

# Map BUILD_ENV to chip target, then to core dir. Lookup is chip-aware:
# if BUILD_ENV is in P4_ENVS, use P4 core dir; otherwise use artoo-esp32 core dir.
PIO_CORE_DIR = $(if $(filter $(P4_ENVS),$(BUILD_ENV)),$(PIO_CORE_DIR_P4),$(PIO_CORE_DIR_ARTOO))

# Use $(PIO) for BUILD_ENV-parameterised firmware targets. Targets that hard-code
# an artoo-esp32 env (`check`) keep bare `pio` on
# purpose: they must stay on the artoo-esp32 core dir even when BUILD_ENV points
# at P4.
PIO = PLATFORMIO_CORE_DIR=$(PIO_CORE_DIR) $(FLOCK) pio

# Only one PlatformIO build may run on this machine at a time (AGENTS.md "The
# build lock"). Every pio invocation below goes through the lock rather than
# relying on the caller to type `flock` in front of make, and tools/pio_lock.py
# holds the lock for exactly as long as the command it execs. Deliberately not
# `?=`: a lock that is one `make FLOCK= build` away from being off is a habit
# again. The escape hatch for a contiguous multi-command window is
# `PROTOR2_PIO_LOCK_HELD=1 flock /tmp/protor2-pio.lock <commands>`.
FLOCK := python3 tools/pio_lock.py

-include user.mk

.PHONY: all help build test test-web test-tools check precheck check-ascii check-action-drift check-setting-words check-parts-drift check-products-drift check-wiring-cards-drift check-console-catalog-drift check-component-drift check-pin-drift check-surface-anatomy check-vocabulary-drift check-board-label-drift check-color-drift check-servo-motion-drift outdated check-build-budgets check-protocol-mirror lint-workflows pw-fixture flash ota uploadfs \
        flash-monitor \
        setup setup-wifi clean monitor console bench-rows bench-auto check-deps

# Default target — launches the interactive wizard
all:
	python3 tools/deploy.py

help: ## Show available targets
	@echo ""
	@echo "  Running 'make' launches the interactive wizard."
	@echo ""
	@echo "  Named targets (power-user / CI):"
	@grep -E '^[a-zA-Z_-]+:.*?## .*$$' $(firstword $(MAKEFILE_LIST)) | \
		awk 'BEGIN {FS = ":.*?## "}; {printf "    %-22s %s\n", $$1, $$2}'
	@echo ""

# ── Core ─────────────────────────────────────────────────────────────────────

build: ## Compile firmware  (BUILD_ENV=artoo_esp32 by default)
	$(PIO) run -e $(BUILD_ENV)
	@python3 tools/check_framework_envelope.py --env $(BUILD_ENV) --quiet

test: ## Run native unit tests
	@python3 tools/suite_pause.py --check && exit 0; \
	$(FLOCK) pio test -e native

# Canonical web-suite invocation. The quoted glob is expanded by node itself:
# `node --test test/test_web/` (directory form) fails with MODULE_NOT_FOUND
# disguised as a one-test failure. The per-test timeout turns a hung test into
# a counted failure instead of a vanished `cancelledByParent` entry.
# tools/slice_verify.py runs the same invocation; keep the flags in sync.
test-web: ## Run web behavioral tests (node:test)
	@python3 tools/suite_pause.py --check && exit 0; \
	node --test --test-reporter=tap --test-timeout=10000 'test/test_web/test_*.js'

# unittest discovery never picks up the node:test files beside the Python
# ones, so each test/test_tools/*.js runs on its own; the first failure fails
# the target. CI runs this target, so the two cannot drift.
test-tools: ## Run tooling tests: Python unittest (incl. slice gate self-tests), then the JS files
	python3 -m unittest discover -s test/test_tools -q -b
	python3 -m unittest discover -s tests/hooks -q -b
	@for f in test/test_tools/*.js; do \
		[ -e "$$f" ] || continue; \
		echo "node $$f"; \
		node "$$f" || exit 1; \
	done

lint-workflows: ## Lint .github/ with zizmor (pacman -S zizmor) and actionlint, as CI pins it
	zizmor --offline .github/
	actionlint -color

pw-fixture: ## Run fixture Playwright scripts in DIR (make pw-fixture DIR=seq)
	python3 tools/pw_fixture.py --dir $(DIR)

check-protocol-mirror: ## Browser half of the protocol-check corpus (firmware half: --native)
	python3 tools/check_protocol_mirror.py

# --fail-on-defect=high as in CI: check_severity only filters what is printed,
# and cppcheck exits 0 whatever it finds without it (#473).
check: ## Static analysis with cppcheck (fails on a HIGH defect, as CI does)
	$(FLOCK) pio check -e artoo_esp32 --fail-on-defect=high

# The seconds-long checks to run before the slice gate (#594). The gate
# reaches the drift checks only after minutes, and reads no ASCII at all.
# check-action-drift also runs the products, wiring-cards, console-catalog and
# Setting-words checks, so they are not listed again. Every check runs, and the
# failed ones are named at the end. BASE is the branch the work forks from, for
# check-ascii (default origin/main).
PRECHECKS = check-ascii check-action-drift check-board-label-drift \
            check-vocabulary-drift check-color-drift check-surface-anatomy

precheck: ## Seconds-long checks to run before the slice gate  (BASE=<branch the work forks from>)
	@failed=""; \
	for t in $(PRECHECKS); do \
	  echo "==> $$t"; \
	  $(MAKE) --no-print-directory $$t || failed="$$failed $$t"; \
	done; \
	if [ -n "$$failed" ]; then echo "precheck: FAILED:$$failed"; exit 1; fi; \
	echo "precheck: ok"

check-ascii: ## Check that lines added since the merge base with BASE (default origin/main) are ASCII
	python3 tools/check_ascii.py $(if $(BASE),--base $(BASE))

check-action-drift: ## CI-gated check that action YAML, C++, and RC fallback metadata align
	python3 tools/check_action_registry_drift.py

# Every Setting the firmware declares has words in the browser (ADR 0068).
# check-action-drift runs it too, which is how the slice gate carries it.
check-setting-words: ## Check every declared Setting has browser words for its refusals
	python3 tools/check_setting_words.py

# Report, never rewrite - the same convention check-action-drift follows, and
# an operator reads the two the same way. It runs the real generator with its
# writes intercepted and byte-compares, so a corrupted output fails twice
# rather than being quietly repaired by the first run.
check-parts-drift: ## Ad hoc check that the parts catalog and its generated outputs align
	python3 tools/check_droid_parts_drift.py

# The Component Registry manifest against docs/products.yaml (#475), in the
# same report-never-rewrite shape: the real generator with its writes
# intercepted, byte-compared, so a hand edit to the manifest fails. check-action-drift
# runs it too, which is how the slice gate carries it.
# To regenerate: python3 tools/generate_component_registry.py
check-products-drift: ## Check the Component Registry manifest against docs/products.yaml
	python3 tools/check_products_drift.py

# Wiring's product cards against the wiring_card entries in docs/products.yaml
# (#458, #475), in the same report-never-rewrite shape, and every card's
# citations against its spec sheet's headings. check-action-drift runs it too,
# which is how the slice gate carries it. To regenerate: python3 tools/generate_wiring_cards.py
check-wiring-cards-drift: ## Check Wiring's product cards against docs/products.yaml
	python3 tools/check_wiring_cards_drift.py

# The Operation Catalog against the registry it is generated from (#474), in the
# same report-never-rewrite shape: the real generator's render functions,
# byte-compared. check-action-drift runs it too, which is how the slice gate
# carries it. To regenerate: python3 tools/generate_console_catalog.py
check-console-catalog-drift: ## Check the Console's Operation Catalog against the action registry
	python3 tools/check_console_catalog_drift.py

# The Component Registry's own report-never-rewrite check, beside the ones above so an
# operator reads them all the same way (#340).
check-component-drift: ## Check the Component Registry manifest against the firmware and the browser
	python3 tools/check_component_registry_drift.py

# include/config.h against docs/pin_map.md, board by board, in the same
# report-never-rewrite shape. Which file is right on which board is read from
# the document's Source of Truth Contract, and each finding names it (#367).
check-pin-drift: ## Check the pins in config.h against the wiring in docs/pin_map.md
	python3 tools/check_pin_drift.py

# The Surface Anatomy's two mechanical rules - no pictograph on a swept surface,
# and every icon reference resolving against the sprite - in the same
# report-never-rewrite shape as the four above (#399, ADR 0066).
check-surface-anatomy: ## Check the operator surfaces against the Surface Anatomy
	python3 tools/check_surface_anatomy.py

# The three D2 guards (#353), in the same report-never-rewrite shape as the five
# above. They keep #298's, #327's and ADR 0033's sweeps from unravelling: a bare
# "controller", a board's own silkscreen baked into copy, and a color literal
# outside :root are each one careless edit away and none of them breaks a test.
check-vocabulary-drift: ## Check that operator copy says which controller it means
	python3 tools/check_vocabulary_drift.py

# Board Component Labels read from include/component_labels.inc, the components
# whose naming is the board's read from BOARD_OUTPUTS[] and the Lane manifest,
# and the config.h/pin_map.md half delegated to check_pin_drift.check() rather
# than implemented a second time (#353, #367).
check-board-label-drift: ## Check that no operator copy carries one board's own labels
	python3 tools/check_board_label_drift.py

# The palette is declared once, in data/style.css :root. This reads everything
# ELSE data/ paints with - an inline <style>, a style attribute, an SVG paint
# attribute, a color constant - because test_style_token_layer.js already walks
# the stylesheet itself through the real cascade (#353, #327).
check-color-drift: ## Check that no surface paints with a color :root has not
	python3 tools/check_color_drift.py

# docs/servo-motion.yaml against the two planners it generates,
# include/servo_motion_model.h and data/servo_motion.js, in the same
# report-never-rewrite shape (#439). To regenerate: python3 tools/generate_servo_motion.py
check-servo-motion-drift: ## Check the generated servo motion planners against docs/servo-motion.yaml
	python3 tools/check_servo_motion_drift.py

outdated: ## List each platform, library and PlatformIO pin beside its newest release (reports only; run before a release)
	python3 tools/outdated.py

check-build-budgets: ## Verify all supported envs stay within flash/RAM budgets
	$(FLOCK) python3 tools/check_build_budgets.py

# Runs automatically after `make build`. Separate target for checking a build
# someone else produced, or for re-checking after a repair. The build budget
# cannot substitute for this: a pristine (envelope-OFF) image is ~111 KB larger
# and still comfortably inside its budget, which is exactly how the 2026-08-29
# regression stayed invisible.
check-envelope: ## Verify an env's custom_sdkconfig actually held in the built framework libs
	python3 tools/check_framework_envelope.py --env $(BUILD_ENV)

# ── Flash: DY-SV5W (default) ─────────────────────────────────────────────────

flash: test ## Flash via USB  (UPLOAD_PORT=/dev/... ; required if two boards are attached)
	@port=$$($(RESOLVE_PORT) --env $(BUILD_ENV)) && \
	  echo "==> flashing $(BUILD_ENV) to $$port" && \
	  PLATFORMIO_UPLOAD_PORT=$$port $(PIO) run -e $(BUILD_ENV) -t upload --upload-port $$port

ota: test ## Flash via OTA  (OTA_IP=artoo.local by default)
	$(PIO) run -e $(BUILD_ENV)_ota
	python3 tools/ota_upload.py --env $(BUILD_ENV)_ota --host $(OTA_IP) --timeout $(OTA_TIMEOUT) --transfer-timeout $(OTA_TRANSFER_TIMEOUT) --host-port $(OTA_HOST_PORT)

# Filesystem upload transport. artoo-esp32 envs upload over OTA through their
# `_ota` env. ESP32-P4 envs have no `_ota` env - there is no OTA transport
# without a network backend - so they upload over USB with the same env and
# port `make flash` uses. Membership in P4_ENVS decides, as for PIO_CORE_DIR.
UPLOADFS_ENV  = $(if $(filter $(P4_ENVS),$(BUILD_ENV)),$(BUILD_ENV),$(BUILD_ENV)_ota)

# The OTA branch goes through tools/ota_upload.py, not pio's `-t uploadfs`.
# PlatformIO invokes espota directly and lets it pick a RANDOM local callback
# port (measured: host_port=21870), which a default-deny inbound firewall drops
# — surfacing as the misleading "No response from device" that OTA_HOST_PORT
# above exists to prevent. `make ota` never hit this because it already routes
# through the wrapper; `make uploadfs` did, and could not upload an FS image to
# the artoo at all. The wrapper also brings the board-identity guard (#252) and
# the project transfer timeout, so the two OTA paths now agree on all three.
uploadfs: ## Upload LittleFS web UI  (OTA to OTA_IP; P4 envs: USB, port resolved; no test gate)
	@if [ -n "$(filter $(P4_ENVS),$(BUILD_ENV))" ]; then \
	  port=$$($(RESOLVE_PORT) --env $(BUILD_ENV)) || exit 1; \
	  echo "==> uploading filesystem for $(UPLOADFS_ENV) to $$port" && \
	  PLATFORMIO_UPLOAD_PORT=$$port $(PIO) run -e $(UPLOADFS_ENV) -t uploadfs --upload-port $$port; \
	else \
	  echo "==> uploading filesystem for $(UPLOADFS_ENV) to $(OTA_IP)" && \
	  $(PIO) run -e $(UPLOADFS_ENV) -t buildfs && \
	  python3 tools/ota_upload.py --env $(UPLOADFS_ENV) --spiffs --host $(OTA_IP) --timeout $(OTA_TIMEOUT) --transfer-timeout $(OTA_TRANSFER_TIMEOUT) --host-port $(OTA_HOST_PORT); \
	fi

# ── Flash: boot log ──────────────────────────────────────────────────────────

flash-monitor: test ## Flash default build via USB then capture boot log
	@port=$$($(RESOLVE_PORT) --env $(BUILD_ENV)) && \
	  echo "==> flashing $(BUILD_ENV) to $$port" && \
	  PLATFORMIO_UPLOAD_PORT=$$port $(PIO) run -e $(BUILD_ENV) -t upload --upload-port $$port && \
	  python3 tools/console_client.py --port $$port --until "init complete" --timeout 30

# ── Setup & tools ────────────────────────────────────────────────────────────

setup: ## First-time setup wizard  (writes user.mk)
	python3 tools/configure.py

setup-wifi: ## Configure WiFi credentials  (writes src/secrets.h)
	python3 tools/configure.py --wifi

clean: ## Remove PlatformIO build artifacts
	$(PIO) run -t clean

monitor: ## Open serial monitor  (UPLOAD_PORT=/dev/... to pick a board)
	@port=$$($(RESOLVE_PORT)) && python3 tools/console_client.py --port $$port

# ── Controller Console: interactive session and bench-row replay ─────────────
# tools/console_client.py has three modes; `monitor` above only ever reached the
# read-only capture one. These two expose the other two. Both resolve the port
# through RESOLVE_PORT exactly as `monitor` does — a literal or defaulted port
# is the fault c0eca355 removed, after `make flash` aimed an ESP32-P4 image at
# the artoo and only esptool's chip check stopped it.
#
# Reference for the client itself, including the directive grammar these sheets
# are written in: docs/console-client.md.

BENCH_ROWS  ?=
ROWS        ?=
SKIP_MANUAL ?=
# A sheet's `http` steps go to the droid's own routes: HTTP_BASE is where
# (http://<droid>), RUN_DIR is where answers kept with `> FILE` are written
# (default output/bench-rows/<sheet>-<timestamp>; the client creates it and
# prints it as RUN-DIR only when the selected rows keep an answer, and never
# under NO_HTTP=1, which keeps nothing),
# NO_HTTP=1 asserts the board has no network and skips them. The client
# refuses a run whose selected rows send `http` steps with neither HTTP_BASE
# nor NO_HTTP.
HTTP_BASE   ?=
RUN_DIR     ?=
NO_HTTP     ?=

console: ## Interactive Console session  (UPLOAD_PORT=/dev/... to pick a board)
	@port=$$($(RESOLVE_PORT)) && python3 tools/console_client.py --port $$port --interactive

bench-rows: ## Replay a Console bench sheet  (BENCH_ROWS=tools/bench_rows/<board>.txt [ROWS=a,b] [SKIP_MANUAL=1] [HTTP_BASE=http://<droid>] [RUN_DIR=dir, default output/bench-rows/<sheet>-<timestamp>] [NO_HTTP=1])
	@if [ -z "$(BENCH_ROWS)" ]; then \
	  echo "BENCH_ROWS is required: a bench sheet is board-specific and is never guessed."; \
	  echo "  make bench-rows BENCH_ROWS=tools/bench_rows/firebeetle2.txt"; \
	  echo "Sheets in this tree:"; \
	  ls tools/bench_rows/*.txt; \
	  exit 1; \
	fi
	@run_dir="$(RUN_DIR)"; \
	if [ -z "$$run_dir" ]; then \
	  run_dir="output/bench-rows/$$(basename $(BENCH_ROWS) .txt)-$$(date +%Y%m%d-%H%M%S)"; \
	fi; \
	port=$$($(RESOLVE_PORT)) && python3 tools/console_client.py --port $$port \
	  --script $(BENCH_ROWS) $(if $(ROWS),--rows $(ROWS)) $(if $(SKIP_MANUAL),--skip-manual) \
	  $(if $(HTTP_BASE),--http-base $(HTTP_BASE)) --run-dir "$$run_dir" \
	  $(if $(NO_HTTP),--no-http)

# The automated half of a bench session (phase 1 of the bench-verification
# skill): the sheet's agent-runnable rows, the console sweep and every
# Playwright script, with a memory log polled the whole way through and a
# table at the end of what each step did to the heap. The Console goes over the
# resolved serial port, exactly as bench-rows. IMAGE is the product image on the
# board (artoo or shipping, as tools/soak.py names it); it is declared, never
# guessed from the payload. Reference: the header of tools/bench_auto.py.
IMAGE       ?=

bench-auto: ## Run a bench session's automated half with a memory log  (BENCH_ROWS=... HTTP_BASE=http://<droid> IMAGE=artoo|shipping [ROWS=a,b] [RUN_DIR=dir])
	@if [ -z "$(BENCH_ROWS)" ] || [ -z "$(HTTP_BASE)" ] || [ -z "$(IMAGE)" ]; then \
	  echo "BENCH_ROWS, HTTP_BASE and IMAGE are required: the board, the droid and its image are never guessed."; \
	  echo "  make bench-auto BENCH_ROWS=tools/bench_rows/artoo_esp32.txt HTTP_BASE=http://10.0.0.22 IMAGE=artoo"; \
	  exit 1; \
	fi
	@port=$$($(RESOLVE_PORT)) && python3 tools/bench_auto.py --port $$port --sheet $(BENCH_ROWS) \
	  --droid $(HTTP_BASE) --image $(IMAGE) $(if $(ROWS),--rows $(ROWS)) $(if $(RUN_DIR),--run-dir $(RUN_DIR))

check-deps: ## Check required OS commands and Python packages are installed
	@command -v python3 >/dev/null 2>&1 || { \
		echo "  MISSING   python3"; \
		echo "            sudo dnf install python3 python3-pip   (Fedora/RHEL)"; \
		echo "            sudo apt install python3 python3-pip   (Debian/Ubuntu)"; \
		echo "            brew install python3                   (macOS)"; \
		exit 1; }
	python3 tools/check_deps.py
