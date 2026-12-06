// =============================================================================
// test/test_web/test_foot_drive_capabilities.js
//
// The Foot Drive page shows the wheel controller's readings because the Foot
// Drive this boot runs reports them, never because it recognises the
// controller (ADR 0042: "a per-member UI possible without the page hard-coding
// member knowledge in JavaScript"; #304, #446).
//
// Since #545 the answer is the status frame's `footDrive.reportsFeedback`, the
// bound backend's, and not the family's capability word: the Flipsky Mini V6
// MK5 reports over VESC UART and not over R/C PWM, which one word per product
// cannot say. One invariant, driven in both directions with the names swapped
// against the answers, so neither "always show the card" nor "show it for the
// hoverboard" survives.
// =============================================================================

import { test } from "node:test";
import assert from "node:assert";

import { statusFrame } from "./helpers/fake_droid.js";
import { loadPageModule } from "./helpers/page_module_env.js";

// Answers the card's `hidden` rather than the card: the DOM stub answers any
// property, `then` included, so an element returned from an async function is
// awaited as a promise that never settles.
const wheelControllerCardHiddenAfterFrame = async (footDrive) => {
  const env = loadPageModule("drive.js");
  const card = env.element("wheel-controller-card");
  // As data/drive.html ships it: hidden until the frame says otherwise.
  card.hidden = true;
  env.pushStatus(statusFrame({ drive: { state: "idle", detail: "" }, footDrive }));
  await env.settle();
  return card.hidden;
};

test("the wheel controller's card follows the running Foot Drive's answer, not its name", async () => {
  assert.strictEqual(await wheelControllerCardHiddenAfterFrame(
    { name: "Flipsky Mini V6 MK5", protocol: "vesc_uart", reportsFeedback: true }), false,
  "a running Foot Drive that reports readings shows the wheel controller's card, whatever it is called");

  assert.strictEqual(await wheelControllerCardHiddenAfterFrame(
    { name: "Hoverboard, hacked firmware", protocol: "hoverboard_gen2x", reportsFeedback: false }), true,
  "a running Foot Drive that reports nothing gets no card, even when it is the hoverboard");
});
