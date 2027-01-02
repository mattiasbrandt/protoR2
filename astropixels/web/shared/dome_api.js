// =============================================================================
// dome_api.js
//
// The one client for the dome's routes (docs/astropixels-api.md), for the
// body web's dome sections, bound there to the dome's address, and later for
// the dome's own pages, bound to their own origin; today those still make
// their own requests. A later change adds its calls here, never a second API
// module.
//
// Every call is a simple request - a GET, or a POST with form fields, and no
// custom header - so a browser on the body's origin sends it without asking
// OPTIONS first, which the dome does not answer.
//
// A call resolves to the dome's answer shape: { ok, recognized, result, why }
// as the dome sent it for an answer word (include/dome_result.h), or
// { ok: true, recognized: true, result: "ok", data } for a document such as
// the status. It rejects when the dome did not answer: no connection, the
// time ran out, or what came back was not an answer.
// =============================================================================
(() => {
  const answerOf = (json) => {
    if (json && typeof json === "object" && typeof json.result === "string") {
      return {
        ok: json.ok === true,
        recognized: json.recognized === true,
        result: json.result,
        why: typeof json.why === "string" ? json.why : "",
      };
    }
    return { ok: true, recognized: true, result: "ok", why: "", data: json };
  };

  const bind = (base = "") => {
    // timeoutMs bounds the whole call; signal lets the caller give up sooner.
    const read = async (path, { timeoutMs = 0, signal = null } = {}) => {
      const abort = new AbortController();
      const stop = () => abort.abort();
      const timer = timeoutMs > 0 ? window.setTimeout(stop, timeoutMs) : null;
      if (signal) {
        if (signal.aborted) stop();
        else signal.addEventListener("abort", stop, { once: true });
      }
      try {
        const response = await fetch(`${base}${path}`, { signal: abort.signal });
        let json;
        try {
          json = await response.json();
        } catch (_error) {
          throw new Error(`The dome's answer to ${path} was not an answer (HTTP ${response.status})`);
        }
        return answerOf(json);
      } finally {
        if (timer !== null) window.clearTimeout(timer);
        if (signal) signal.removeEventListener("abort", stop);
      }
    };

    return {
      base,
      identity: (options) => read("/api/identity", options),
      status: (options) => read("/api/status", options),
      // The dome's event stream. A page holds at most one (the dome allows
      // two streams in all): on the body, the loader's, shared by every
      // section.
      events: () => new EventSource(`${base}/api/events`),
    };
  };

  window.PADomeApi = { bind };
})();
