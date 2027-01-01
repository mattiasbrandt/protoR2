# The dome runs protoR2astropixels from this repository, and the body's web is its main web

Status: accepted (2026-12-31, issue #636). Settled with the operator in epic #636,
with the operator's later notes of 2026-12-31. Describes the **target**: at
`b0930315` none of it is built, and the Dome Controller still runs AstroPixelsPlus.

## Context

protoR2 has always been half of a droid's firmware. The Dome Controller runs
AstroPixelsPlus on the ReelTwo library, from a separate repository with its own
docs, and protoR2's ADRs describe that dome from outside:

- **The dome cannot report.** ADR 0045 records that the body's model of the dome
  "records what protoArtoo commanded, never what the device is", and deferred
  having the dome report light state back because that would commit the dome
  firmware to a new contract from a body-side ticket. ADR 0063 and ADR 0067
  inherit the rule, so the body's web can only show what it sent.
- **The dome carries a second copy of the sequences.** ADR 0004 moved the `DM:`
  sequences to the body and kept the dome's own as a fallback.
- **The body guesses the dome's panels.** ADR 0004 decision 8 tracks toggles from
  the body's own sends because the dome has no panel-state query, and closes the
  latched groups on body boot and on a dome reconnect; decision 9 resyncs with a
  close on estop clear.
- **The old firmware returned the dome's WiFi password from a route.**

Epic #636 retires AstroPixelsPlus and ReelTwo and replaces them with protoR2astropixels, our own Dome
Controller firmware, built here. That changes each of the points above, so the decisions are
recorded once, here, before any dome code lands.

AstroPixels is Darren Poulson's hardware. protoR2astropixels is independent
firmware for it.

## Decision

**protoR2 becomes a droid control system with two firmwares: protoR2 on the Body
Controller, and protoR2astropixels on the Dome Controller. The body leads the
droid; the dome runs itself.** The sixteen points below are the operator's, except
where one says otherwise.

1. **Second firmware, not a Board Variant.** protoR2astropixels (subtitle *Dome
   Controller*) is a second firmware in this repository, with a separate role. It
   is not a Board Variant (ADRs 0028, 0029): it gets no `PA_BOARD` value, and has
   its own build environment, size limit and release files.

2. **The dome runs on its own** lights, holos, panels, setup and `:SE` sequences,
   without a body. The body keeps sound, Dome Rotation, `DM:` sequences and Learned
   Sequences.

3. **Body estop** ends all dome motion and takes the pulse off every panel and holo
   servo. Lights stay on.
   - **Anyone may switch the dome's estop on. Only the body the dome is linked to
     can clear it,** never another device on the network: latching only stops
     things, clearing allows movement.
   - **Stop on the dome also ends the body's running sequence.** Without a body,
     **Stop and hold** blocks all dome movement until it is released, also across a
     restart of the dome.
   - Stop, Sleep Mode and estop end every light show, and each display returns to
     its resting look. No light goes dark on Stop or estop.

4. **Losing protoR2link is not an estop.** `:SE` finishes, lights continue, panels
   stay put. For a dome that reports its panels (protoR2astropixels) the rules
   below hold; with AstroPixelsPlus the body keeps today's behaviour in all of
   this.
   - **A returning link moves nothing and resets no light.** The body's running
     sequence ends as today, through Run Takeover with outcome `reconnect`.
   - **The body tidies up only what its own sequences left open**: panels a body
     sequence opened whose closing step or clean-up could not run, or could not be
     delivered, because an estop, Sleep Mode or a link gap ended it. Pie panels
     count as well as ring panels. A group the builder opened on purpose with a
     finished toggle stays open. The body acts after an estop clear, after waking
     when Sleep Mode ended a sequence, and after a link gap; never at power-up or
     after a restart of either board. It closes only panels a fresh Dome Report
     shows open and not busy, with one `:CL$<mask>` request, and resets no light.
   - **Toggles follow the Dome Report**: `DM:PIES`, `DM:LOW` and `DM:OPENALL` read
     "open" from the report while it is fresh, and from the body's own toggle state
     otherwise.
   - **The dome reports its panels** on one link line, `#APPS`: which panels were
     last sent anywhere but closed, and which a show the body did not start holds
     now. It is "sent to", never "is at".
   - **A dome `:SE` cut off by an estop** leaves its panels where they stopped until
     Close all; the estop clear moves nothing.
   - **The dome does not remember an estop across its own restart.** The body sends
     it again when the link is back; until then a press on the dome can move a
     panel. Stop and hold is remembered.

5. **`:SE00` stops where it is and lets go; `:CL00` closes.** `:ST00` is a second
   name for `:SE00`. That alias is a coordinator default, not an operator decision.

6. **Nothing moves at power-up,** holos included.

7. **The body's web is the main web** for configuring, setting up and
   troubleshooting the dome. The browser talks to the dome's API directly over
   WiFi; the body does not relay that traffic.
   - **The dome's own pages are light and basic**: plain controls in protoR2's
     colours and wording, no pictures, animation or live drawing.
     - They cover first setup and use without a body: WiFi, status, panel and
       holo setup, Open/Close/Stop, `:SE`, picking an effect, brightness, update,
       backup and restore.
     - Live views, previews, the look editor, the Holo Moods sliders, the dome log
       view, the drawing of the dome and sequence editing are body web only.
   - **Never cut for space:** the dome's API, effects, servo logic, link and
     safety. The API is complete even where the dome's own page shows none of it.
   - **The embedded pages have their own budget,** checked in the build beside the
     firmware size limit.
   - **The body web's dome sections are stored in the dome's firmware.** The body's
     pages load them from the dome over WiFi, and they look and work as part of the
     body's web.
     - The body stores only a small loader and the message shown when the dome is
       not reachable.
     - The sections have their own budget in the dome's build.
     - A body page gates each section on what the dome says it provides, never on
       a product name.

8. **Inside protoR2 we use the web API,** expanded as far as we need.
   - Pages never send command text. Every control uses a dome API route with named
     fields and gets a structured answer.
   - MarcDuino commands stay the legacy, shared community way in. They carry
     sequences, sleep, estop and heartbeat on protoR2link, and serve outside
     controllers and tools through `POST /api/cmd`, UDP, serial and USB.
   - The parser turns a MarcDuino line into the same internal action the API route
     creates. Stop, estop, sleep, ownership and "only confirmed servos" live in that
     action, never in a parser or a route.

9. **Reported state.** The dome reports what it is really playing and doing: the
   **Dome Report**. The body's web shows that report labelled as the dome's report.
   - A servo's position stays "sent to", never "is at": nothing reads a servo back.
   - With AstroPixelsPlus in the dome, the body shows commanded intent, as today.

10. **Health at the body's quality.** The dome reports its health and diagnostics
    through one health route and one health card (#640, #659).
    - Every later change adds its own counters, error states and loop timing there,
      and none invents a second health route.
    - Collecting stays cheap: fixed counters, no heap in the loop, nothing logged per
      frame.
    - Memory figures use the body's names and meanings, so one page part and one set
      of tools read both.

11. **The design target is the ESP32-WROOM-32 with exactly 4 MB flash and no
    PSRAM.** Every change states the RAM and flash its design needs.

12. **One servo system for body and dome.** Settings, motion, easing, setup, Prove,
    status, API field names, web page parts and health signals are the same on both.
    - A servo controller is a Component Member behind the existing servo seam
      (`include/servo_backend.h`). Nothing above the seam names a product, an I2C
      address or a board number.
    - Several controllers may be fitted at once. The dome's default list (two
      PCA9685) is a starting suggestion, not a rule.
    - The body's own servos gain status, Prove and put back in their own change
      (#664). A set-up body servo keeps moving exactly as it does now.
    - No panel is ever moved faster than its setup allows, flutter included.

13. **Passwords, and the one way the body shares its WiFi.**
    - **No route on either firmware returns a password,** no log carries one, and no
      backup exports one.
    - **The one exception: the body sends its WiFi name and password to the dome,**
      so the dome joins the body's network in one press. It does so:
      - only over the slip ring, never over WiFi;
      - only to a dome that says it is protoR2astropixels;
      - only on the builder's press.

      The password is never shown, logged, exported or returned by a route on
      either side (#639 sends it, #658 has the button).

14. **The way back to AstroPixelsPlus** is a full flash copy of the same ESP32,
    taken before the first upload. The restore is not rehearsed.

15. **The body leads the droid; the dome runs itself.** protoR2 is a droid control
    system with two firmwares: **protoR2** on the Body Controller, which every
    builder starts with, and **protoR2astropixels** on the Dome Controller, which is
    optional.
    - The Body Controller decides what the droid does: driving, radio control,
      sound, Dome Rotation, Learned Sequences, and the estop for the whole droid.
    - The Dome Controller decides how its own panels, holos and lights carry that
      out. For example, the body asks for a panel to open, and the dome applies that
      panel's saved positions, speed and easing.
    - Each keeps working when the other is missing, and neither moves anything
      because the link was lost.
    - Neither board is called "master" or "slave". Both role names stay, and the
      body firmware is not renamed.
    - The body asks the dome what it can do, never which product it is, and with
      AstroPixelsPlus in the dome it keeps today's behaviour. The dome's panel report
      (point 4) is how the body learns what the dome's panels were last sent.

16. **Four architecture rules**, one line each:
    - One body module holds what the body knows of the dome (firmware, address,
      link, the dome's panel report); callers ask it what the dome can do, never
      which product it is.
    - One shared definition of every protoR2link line with fields, compiled into
      both firmwares, and one place on the body (the Arbiter's step) that decides
      what is sent next, with every slip-ring write going through one function.
    - Stop belongs to the dome's action layer: one ordered list of what a stop ends,
      run by Stop, hold, estop and sleep; the lights only end lights.
    - One claim rule for servo outputs and lights: the newest claim wins on that
      output only, and clean-up happens only there.

**What stays.** ADR 0009 is kept: the dome still serves its own layout, and the
body still never parses it. ADR 0003's transport rule (the slip ring first, WiFi
as the fallback) and ADR 0005's Arbiter stay the body's protoR2link; point 16 puts
the choice of what is sent next in the Arbiter's step rather than beside it. ADR
0032 holds for the dome as it does for the body: a network fault never restarts the
Dome Controller and never degrades a droid function.

## Considered options

- **Improving AstroPixelsPlus in place.** Rejected: AstroPixelsPlus and ReelTwo
  are retired.
- **The dome as a Board Variant** (ADR 0028). Rejected: it is a different role,
  not a different board. A Board Variant is a pin map, a build environment and a
  size-budget entry for the same firmware, and ADR 0029's capability gates are the
  body's.
- **The body relaying the dome's web traffic.** Rejected: the slip-ring link is
  9600 baud, and the body's image and heap are nearly full.
- **The dome's web server.** PsychicHttp, the body's stack, is chosen, so the body's
  web server protections are reused. ESPAsyncWebServer is rejected: the body left
  it (#53; ADRs 0018, 0020, 0021, 0024) because it gave no safe place for a
  response deadline.
- **The body assuming a ring close after a reconnect or an estop clear with a
  reporting dome.** Rejected by the operator, 2026-12-31: a returning link must
  move nothing, and the body closes only what its own sequences left open, from the
  Dome Report.
- **Pages that post command text.** Rejected by the operator, 2026-12-31.
- **Full dome pages built into protoR2astropixels.** Rejected for flash and RAM
  headroom on a 4 MB ESP32 without PSRAM.
- **The body web's dome sections in the body's filesystem image.** Rejected: the
  artoo-esp32 image had 8 free blocks of 128 at `b0930315`, kept for Learned
  Sequences and takes, and the sections need more.
- **Keeping intent-not-truth for a reporting dome.** Rejected: it would hide what
  the dome actually plays.
- **Never sending a password between the controllers.** Rejected: setting the
  dome's WiFi from a phone joined to its access point is the most fiddly step of a
  first install, and the slip ring is the droid's own wire.
- **Sending the WiFi share over UDP as well.** Rejected: the password would cross
  the WiFi.

## Consequences

- **One ADR set describes both firmwares.** Later dome work cites this ADR and the
  glossary instead of the epic.
- **Six earlier ADRs are amended, not rewritten.** ADRs 0004 and 0008 (the dome no
  longer carries `DM:` sequences; toggles and the clean-up after an estop clear or
  a reconnect follow the Dome Report), ADR 0043 (the estop release reaches the
  dome's servos, and a servo board that answers again comes back limp), and ADRs
  0045, 0063 and 0067 (a reporting dome is shown as the Dome Report). Each carries a
  dated section of its own; its original decision text stands as history.
- **The rules on what the body shows, how toggles read and what the body tidies up
  are conditional on the dome reporting.** With AstroPixelsPlus in the dome those
  stay as today: commanded intent, the body's own toggle state and today's resync.
  Points 1, 11, 12, 13 and 14 hold whatever runs in the dome, among them the body's
  own servo work (#664) and that no body route returns a password.
- **The glossary gains protoR2astropixels and Dome Report,** and **Dome Controller**
  stays the role: the board is AstroPixels, the firmware is protoR2astropixels or
  AstroPixelsPlus.
- **The dome's servo positions are never shown as fact.** The Dome Report carries
  the width each servo was last sent; nothing reads a servo back, on either board.
- **The way back is a flash copy, not a rehearsed restore.** A builder who wants
  AstroPixelsPlus back writes that copy to the same ESP32.
- **protoR2astropixels is not Tested** until it has run on the operator's droid
  (#695). Until a release carries it, the public docs call it in development.
- **Licences are best effort.** AstroPixelsPlus and ReelTwo are LGPL-2.1: a file
  that carries their code keeps its notice and credits its source.
