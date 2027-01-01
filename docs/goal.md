# protoR2 Goal

This document defines the durable technical direction for protoR2.

## Table of Contents

- [Objective](#objective)
- [System Scope](#system-scope)
- [Target Hardware Profile](#target-hardware-profile)
- [Technical Support Intent](#technical-support-intent)
- [Open Source and Transparency Commitments](#open-source-and-transparency-commitments)
- [Architecture Goals](#architecture-goals)
- [Operational and Safety Goals](#operational-and-safety-goals)
- [Interface and Integration Goals](#interface-and-integration-goals)
- [Operator Capability Baseline](#operator-capability-baseline)
- [How protoR2 Differs From Other Community Stacks](#how-protor2-differs-from-other-community-stacks)
- [Out of Scope](#out-of-scope)
- [References](#references)

## Objective

protoR2 targets a complete open-source ESP32 control system for R2D2 (astromech) droids, with predictable control behavior, explicit subsystem ownership, and maintainable long-term operation. It is two firmwares from one repository: protoR2 on the Body Controller, which every droid starts with and which leads the droid, and protoR2astropixels on the Dome Controller, optional and in development, which runs the dome's own panels, holos and lights. Each subsystem is a Component Family whose products are peers: the builder fits the one they own, and the firmware supports it through one interface rather than through a board- or vendor-specific build.

The Component Registry (`docs/products.yaml`) is the source for each product's state, in three words: **Supported** (it is in the project and works), **Tested** (it has run on a real droid), and **Roadmap** (planned).

It also explicitly targets builders whose droids are primarily static display pieces for day-to-day use, where control from tablet or computer browser workflows is preferred over convention-style roaming with large RC radios.

## System Scope

| Scope boundary | Included | Excluded |
|---|---|---|
| Firmware ownership | body controller responsibilities: drive, RC input, safety, web API/UI, audio ownership, body actuators, Dome Rotation, `DM:` sequences and the estop for the whole droid; dome controller responsibilities (protoR2astropixels, in development): the dome's own panels, holos, lights and `:SE` sequences, and how the body's requests to them are carried out | dome firmware for dome boards other than AstroPixels |
| Integration contract | body-dome interoperability for coordinated behavior | one-vendor lock to a single transmitter/receiver family |
| Operations | operator-facing configuration and diagnostics surfaces | proprietary app-only control requirement |
| Engineering workflow | reproducible build, test, verification, and support practices | undocumented ad-hoc operation paths |

## Target Hardware Profile

| Family | Supported | Direction |
|---|---|---|
| Body Controller | Artoo PCB (artoo.uk, a generic ESP32 clone; Tested); FireBeetle 2 (ESP32-P4) | a new board is a Board Variant: pin map, build environment and size budget, not a fork |
| Radio Controller | HotRC DS-650 (Tested); RC Radio; RC Receiver - PWM and SBUS; or none fitted, driving from the web | Roadmap: RC Receiver - ELRS, Xbox Controller |
| Body servo controller | Body controller board GPIO (Tested); PCA9685 | Roadmap: Pololu Maestro |
| Foot Drive | Hoverboard, hacked firmware; Flipsky Mini V6 MK5 (FireBeetle 2 only); Sabertooth 2x32 | protocol-contract compatibility over vendor lock |
| Dome Rotation | ISDT ESC70 RC ESC (Tested); SyRen 10 | a SyRen 10 in R/C mode is meant to run as a Dome ESC on the dome pin, not yet tried |
| Dome Controller | AstroPixels Plus over protoR2link (Tested) | protoR2astropixels, our own firmware for the AstroPixels board, in development, designed to report what the dome plays, with the body's web as its main web. Roadmap: Teeces; explicit command/status ownership boundaries |
| Sound | body-side ownership; DY-SV5W (Tested), MP3 Trigger and CHIRP Audio Trigger (Tested) behind one interface, picked at runtime | Roadmap: DFPlayer Mini |
| Actuators | the board's Outputs (each a servo or an LED strip, named by what the board prints) | servo/LED role flexibility without architecture fork |

## Technical Support Intent

| Support dimension | Intent |
|---|---|
| RC modes | standard_pwm, single_sbus, dual_sbus; or no Radio Controller fitted. ELRS is Roadmap |
| Usage focus | static-display-first operation with convenient tablet/computer control for regular use, and RC driving for roaming |
| Hardware model | each subsystem a Component Family of peer products, picked at runtime on Configuration; one firmware image per board works with every Supported product |
| Configuration model | runtime configuration for normal workflows, persisted state, validated API boundaries |
| Compatibility model | protocol/interface contract first, not binary-vendor lock |
| Integration stability | component variation is expected; external integration surfaces should remain stable |

## Open Source and Transparency Commitments

Commitments that must remain true:
- firmware, build configuration, and web UI source are publicly available
- protocol and integration behavior are documented, not hidden behind binary-only releases
- reused community patterns and ideas are acknowledged through references and repository history
- core body-controller functionality does not depend on private paid firmware blobs

Positioning:
- protoR2 can reuse shared community hardware patterns while keeping implementation, behavior, and evolution transparent and community-auditable

## Architecture Goals

| Architecture pillar | Target outcome |
|---|---|
| Real-time behavior | deterministic loops, non-blocking control paths, predictable fail-safe outputs |
| Hardware ownership | explicit peripheral ownership by task/subsystem boundaries |
| Modularity | protocol-specific details isolated behind stable internal contracts |
| Separation of concerns | minimal cross-coupling between UI concerns and control-loop concerns |
| Maintainability | architecture/interface-focused docs and extensibility without safety regressions |

## Operational and Safety Goals

| Safety/operations pillar | Target outcome |
|---|---|
| Safety layering | independent stop paths from input acquisition through output transport |
| Estop semantics | latching estop behavior requiring explicit clear action |
| Recovery posture | watchdog-backed fail-safe recovery behavior |
| Operator reliability | no hidden control-mode transitions and explicit link/failsafe visibility |
| Diagnostics | practical field-troubleshooting surfaces for state and fault context |
| Verification posture | repeatable validation with test/build/API evidence paths |

## Interface and Integration Goals

| Interface pillar | Target outcome |
|---|---|
| API contracts | stable operator-facing HTTP/SSE surfaces with explicit validation and bounded error behavior |
| API evolution | compatibility-oriented contract change discipline |
| Web UX model | browser-first workflow from setup through runtime control |
| Operator target devices | desktop-first, tablet-second usage profile |
| Static-display operator flow | practical parked/bench-side operation without mandatory handheld RC radio usage |
| Recovery accessibility | direct access to configuration, diagnostics, and recovery actions without app lock-in |
| Dome coordination | explicit body-dome routing boundaries and unambiguous audio ownership during coordinated sequences |

## Operator Capability Baseline

The following baseline captures what protoR2 is expected to provide in normal operation.

Control and safety baseline:
- RC control supports standard_pwm, single_sbus and dual_sbus modes (ELRS is Roadmap), and a droid with no Radio Controller fitted drives from the web
- drive output paths enforce safety limits before transmit
- estop behavior remains latching and explicit-clear
- failsafe status is visible in diagnostics and API surfaces

Operator surface baseline:
- browser-accessible setup, control, and diagnostics are first-class workflows
- static-display operation is a first-class use case, not a secondary mode
- runtime settings persist without firmware rebuild for normal operation
- status and health surfaces expose link state and control state for troubleshooting

Audio and body-dome baseline:
- body-side audio ownership is the default architecture
- dome link behavior supports coordinated command routing with explicit responsibility boundaries

Hardware support baseline:
- Supported hardware is what the Component Registry marks `supported`: two Body Controllers (Artoo PCB, FireBeetle 2), and at least one product in every other family
- a Roadmap product is never described as Supported
- drive integration on the artoo-esp32 Board Variant: it has one drive UART, the hoverboard by default and a Sabertooth 2x32 as the alternative (ADR 0029, amended 2026-12-06); other Board Variants may default to a different drive backend where their wiring allows it (ADR 0029)
- component-level compatibility remains contract-driven and documented

## How protoR2 Differs From Other Community Stacks

### Stack Profile Snapshot (Capabilities + Typical Component Footprint)

This table captures stack posture and typical hardware assumptions.

| Stack | Typical controller hardware profile | Typical control input profile | Typical drive/audio profile | Source and distribution posture |
|---|---|---|---|---|
| protoR2 | ESP32 Body Controller (Artoo PCB, FireBeetle 2 ESP32-P4) | RC receivers (PWM/SBUS) plus browser UI, or browser only | pluggable Foot Drive (hoverboard today; artoo-esp32 has one drive UART: the hoverboard by default, a Sabertooth 2x32 as the alternative, ADR 0029, amended 2026-12-06) plus body-owned audio modules (DY-SV5W, CHIRP Audio Trigger, MP3 Trigger) | fully open repository target (firmware + web + docs) with no binary-only paywall goal |
| Padawan360 | Arduino 2560 or Mega ADK (UNO possible) plus USB Host Shield | Xbox 360 wireless controller plus Xbox wireless USB receiver | Sabertooth (feet), SyRen (dome), MP3 Trigger audio; I2C-centric peripheral control model | public code and long-running community documentation are available |
| ShadowMD | Arduino 2560/Mega ADK plus USB Host Shield as a master coordinating MarcDuino/Benduino nodes | 1-2 PS3 Move Navigation controllers via CSR-class BT dongle | Sabertooth 2x32A (feet), SyRen 10 (dome), MP3 Trigger-class audio, XBee integration, sequence/animation routing to dependent nodes | ◐ public implementations/docs exist, but maintenance and exact architecture vary by fork/build |
| ShadowRC (Printed-Droid fork lineage) | Arduino Mega 2560/Mega ADK as main controller with MarcDuino integration path | RC radio/receiver model (Turnigy Evolution plus iBus-class receivers documented) | Sabertooth (feet), SyRen 10 (dome), direct MP3 Trigger plus parallel MarcDuino sound/panel control | ◐ public documentation and source publication are documented for this fork lineage; name now overlaps with unrelated closed-source software |
| DroidLink | ESP32-S3 master/slave/display model documented publicly | RC-centric operation with display plus web-installer workflow | ESC/Sabertooth/SyRen modes and DFPlayer wiring documented | ◐ docs are public, but firmware is license-gated via paid installer |
| Benduino | MarcDuino-derivative node system running on Arduino Pro Mini 5V/16MHz (or Nano) with multiple board variants | typically integrated into MarcDuino/ShadowMD-style upstream controller stacks | panel movement, lights, sound orchestration; can also be configured as BodyMaster in specific flash profiles | ◐ ecosystem documentation is public, while firmware lineage/rights are split across MarcDuino/BetterDuino-era contributors |
| AstroCAN | CAN-centered modular hardware ecosystem (shield, bridge, AutoDome, 232, lighting modules) | depends on host/controller stack integrated with AstroCAN modules | strong distributed module and transport emphasis | ◐ public ecosystem information is available; firmware openness varies by module/project |

### Capability Alignment Matrix

| Comparison axis (capability + required hardware emphasis) | protoR2 | Padawan360 | ShadowMD | ShadowRC | DroidLink | Benduino | AstroCAN |
|---|---|---|---|---|---|---|---|
| Source transparency and attribution posture | ✅ open code and documented behavior are explicit goals | ✅ public repo and open sketch lineage | ◐ public forks exist, but not one canonical maintained source line | ◐ published as open fork lineage in documented 2021 release context; name now overlaps with unrelated closed-source software | ◐ docs public, firmware distribution license-gated | ◐ public docs describe lineage and rights boundaries; canonical firmware location varies by generation | ◐ ecosystem docs public; firmware openness depends on module/project |
| Core hardware dependency profile | ✅ ESP32 body controller + RC receiver + browser control path | ✅ Arduino + USB Host Shield + Xbox receiver/controller + Sabertooth/SyRen + MP3 Trigger | ✅ Arduino Mega/ADK + USB Host Shield + CSR BT + PS3 Nav + Sabertooth/SyRen + MarcDuino/Benduino node topology | ✅ Arduino Mega/ADK + RC TX/RX (iBus profile) + Sabertooth/SyRen + MP3 Trigger + MarcDuino stack | ✅ ESP32-S3 Master/Display/Slave model + licensed installer workflow | ✅ Arduino Pro Mini/Nano class node with terminal-rich board variants and compatibility with MarcDuino/BetterDuino ecosystems | ✅ CAN module stack with bridge/shield/module ecosystem |
| Body-controller firmware as primary project identity | ✅ the Body Controller leads; the dome firmware is part of the project | ✅ classic body sketch identity on Arduino | ✅ controller sketch identity in public implementations | ✅ RC-first body-control firmware evolution from ShadyRC with MarcDuino integration | ❌ docs emphasize install/use flow over open body firmware internals | ◐ often positioned as subsystem/node firmware, with optional BodyMaster usage in specific configurations | ❌ ecosystem primarily framed as modular CAN platform |
| Browser-first operator workflow without mandatory app | ✅ explicit goal, including static-display-first tablet/computer operation | ❌ controller-first (Xbox) in public baseline | ❌ controller-first in public baseline | ❌ transmitter/receiver-first control model, not browser-first | ◐ web installer/config flow present, but tied to licensed firmware delivery | ❓ unknown/integration-dependent | ◐ depends on integrated host stack |
| RC receiver-first architecture (PWM/SBUS families) | ✅ explicit target | ❌ public baseline emphasizes Xbox controller + USB host | ❌ public baseline emphasizes PS3 navigation controllers | ✅ explicit RC radio/receiver-first architecture (iBus profile documented) | ✅ SBUS wiring/configuration is documented | ❓ unknown/integration-dependent | ◐ depends on attached control stack |
| Protocol-contract drive integration, not vendor lock | ✅ explicit technical target (artoo-esp32 has one drive UART and defaults to the hoverboard on it, with a Sabertooth as the alternative; other Board Variants may default differently, ADR 0029) | ❌ public baseline uses Sabertooth/SyRen drive stack | ❌ public baseline uses Sabertooth/SyRen drive stack | ❌ documented stack centers on Sabertooth/SyRen plus MarcDuino ecosystem | ❌ public baseline emphasizes ESC and Sabertooth/SyRen modes | ❓ unknown/integration-dependent | ❌ CAN module ecosystem focus, not hoverboard UART focus |
| Body-dome coordination transport model | ✅ bidirectional serial body<->dome goal | ✅ I2C is a documented core mechanism for connected component control | ✅ explicit master-to-MarcDuino/Benduino orchestration model | ✅ full MarcDuino function-code integration for dome/body panel and holo/lighting control | ✅ multi-node master/display/slave model is central | ✅ explicitly designed as MarcDuino-compatible animation/control node within distributed controller topologies | ✅ distributed inter-module communication is a central theme |
| Default audio ownership stance | ✅ body audio authority target | ◐ MP3 Trigger in body baseline; ownership varies by build | ◐ often MarcDuino/stack dependent | ✅ direct MP3 Trigger control plus parallel MarcDuino sound-path support is documented | ◐ DFPlayer path documented; ownership may be architecture-dependent | ◐ Benduino node handles sound triggering in distributed MarcDuino-style setups; final ownership depends on stack wiring/topology | ❓ depends on integrated module topology |

Note on evidence quality:
- Some ecosystems have clear public technical sources (Padawan360 docs + public repo, ShadowMD KB/fork data, ShadowRC fork KB data, DroidLink docs, AstroCAN overview).
- ShadowRC statements in this table refer to the Printed-Droid fork lineage and not to unrelated newer closed-source software using the same name.

## Out of Scope

- replacing all community ecosystems with a single monolithic stack
- undocumented protocol changes that break integration contracts
- one-off hardware hacks as default behavior

## References

Core references:
- [docs/status.md](status.md)
- [docs/topology.md](topology.md)
- [docs/pin_map.md](pin_map.md)
- [docs/api.md](api.md)
- [docs/console.md](console.md)
- [docs/console-protocol.md](console-protocol.md)
- [docs/failsafe.md](failsafe.md)
- [docs/commands.md](commands.md)

Community references used for comparison context:
- ShadowMD (hardware/profile overview): <https://www.printed-droid.com/kb/shadow-md-droid-control-system/>
- Padawan 360 (hardware/profile overview): <https://www.printed-droid.com/kb/padawan-360/>
- Padawan360 public code: <https://github.com/dankraus/padawan360>
- Padawan360 Astromech Wiki: <https://astromech.net/droidwiki/PADAWAN360>
- ShadowRC / ShadyRC fork overview: <https://www.printed-droid.com/kb/shadowrc-shadyrc-fork/>
- ShadowRC: <https://shadowrc.com>
- DroidLink docs: <https://github.com/DroidLink/DroidLink_Docs>
- Benduino system overview: <https://www.printed-droid.com/kb/benduino-system/>
- AstroCAN overview: <https://nextgenastromech.net/?page_id=614>
