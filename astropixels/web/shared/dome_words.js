// =============================================================================
// dome_words.js
//
// The one wording of the dome's answers (include/dome_result.h): each answer
// word, and each reason a `blocked` answer gives, as the sentence a builder
// reads, and why the dome's last WiFi join failed. Shared by the dome's own pages and the body web's dome sections, so a
// refusal reads the same wherever it is seen. A later change adds its reason's
// sentence here, in the change that adds the reason.
// =============================================================================
(() => {
  const RESULTS = {
    ok: "Done.",
    unknown: "The dome does not know that request. Update the dome's firmware.",
    "bad value": "The dome could not use that. Check the value or the file, and try again.",
    "too long": "That is too big for the dome. Use a smaller value or file.",
    asleep: "The dome is asleep. Wake it, then try again.",
    busy: "The dome is busy. Try again in a moment.",
  };

  const BLOCKED = {
    "not set up": "Set this part up first.",
    estop: "The estop is on. Clear it on the body first.",
    "not fitted": "That part is not fitted on this dome.",
    "out of service": "That part is out of service. Check it, then put it back in service.",
    "not from the body": "Only the droid's own pages can ask for that. Open the page from the dome or the body.",
    moving: "The dome is moving. Wait for the move to finish.",
    memory: "The dome is short of memory. Close other tabs and try again.",
    "backup in progress": "A backup is running. Wait for it to finish.",
    "wrong firmware": "That file is not firmware for this board.",
    "no previous version": "There is no earlier firmware to go back to.",
    "needs the slip ring": "Only the body can send that, over the slip ring.",
  };

  const sentence = (result, why) => {
    if (result === "blocked") {
      return BLOCKED[why] || "The dome refused that.";
    }
    return RESULTS[result] || "The dome answered with a word this page does not know. Update the page.";
  };

  // wifi.lastError (GET /api/status, GET /api/wifi): why the last join failed.
  // Any other reason arrives as its number.
  const WIFI_ERRORS = {
    none: "",
    wrong_password: "wrong password",
    not_found: "network not found",
    no_address: "joined, but got no address",
    not_started: "the join would not start",
  };

  const wifiError = (lastError) => {
    if (lastError === undefined || lastError === null) return "";
    if (lastError in WIFI_ERRORS) return WIFI_ERRORS[lastError];
    return `could not join (reason ${lastError})`;
  };

  window.PADomeWords = { sentence, wifiError };
})();
