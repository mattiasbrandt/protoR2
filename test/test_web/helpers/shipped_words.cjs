// =============================================================================
// test/test_web/helpers/shipped_words.cjs
//
// The shipped words table's lookups (data/web_api.js labelOf, unsetOf,
// timingOf, rowTimingOf), for a harness whose PAApi is a stand-in. A page
// reads a Setting's label, what a never-set one stands for, and when it takes
// effect from the one table (ADR 0068, second amendment, #432), so a stand-in
// PAApi carries these four from the shipped file itself - never a copy of the table, which would be a second
// home for the words the check exists to keep to one. The RC Channel's words
// (isRcChannelSource, rcSourceLabel, rcChannelTitle; #451) come along for the
// same reason: the RC page and the Dashboard both say a channel through them.
// sayRefusal words a refusal from its field, reason and accepts by that table
// (ADR 0068, ADR 0070), so a page's refusal reads as it ships.
// CommonJS, so the suites written either way can load it.
// =============================================================================
const vm = require("node:vm");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");

const source = readFileSync(join(__dirname, "../../../data/web_api.js"), "utf-8");

const shippedWords = () => {
  const window = {};
  // The caller's Error, so sayRefusal() knows a refusal the harness throws as
  // one: an Error from this context's own realm would fail its instanceof.
  vm.runInNewContext(source, { window, URLSearchParams, Error });
  const { labelOf, unsetOf, valuesOf, timingOf, rowTimingOf, isRcChannelSource, rcSourceLabel, rcChannelTitle, sayRefusal } =
    window.PAApi;
  return { labelOf, unsetOf, valuesOf, timingOf, rowTimingOf, isRcChannelSource, rcSourceLabel, rcChannelTitle, sayRefusal };
};

module.exports = { shippedWords };
