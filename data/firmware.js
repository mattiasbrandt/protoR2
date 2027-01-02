// =============================================================================
// firmware.js
//
// The Firmware surface: the two images a builder puts on the droid over the
// air, and the reboot. A firmware file is read before it is sent, and the
// dome's firmware is refused here as the controller would refuse it. Writes:
//   POST /upload/firmware    the controller's own program
//   POST /upload/filesystem  the web UI's files
//   POST /api/reboot         start the controller again
// =============================================================================
(() => {
  const fileInput = document.getElementById("fw-file");
  const uploadButton = document.getElementById("upload-fw-button");
  const rebootButton = document.getElementById("reboot-button");
  const progressWrap = document.getElementById("fw-progress");
  const progressBar = document.getElementById("fw-bar");
  const progressStatus = document.getElementById("fw-status");

  // The filesystem upload's own elements, looked up beside the firmware's
  // rather than halfway down the file: setUploadBusy below disables the
  // filesystem button too, and reading a const declared after it worked only
  // because nothing calls it until a click arrives.
  const fsFile = document.getElementById("fs-file");
  const uploadFsButton = document.getElementById("upload-fs-button");
  const fsProgressWrap = document.getElementById("fs-progress");
  const fsProgressBar = document.getElementById("fs-bar");
  const fsProgressStatus = document.getElementById("fs-status");

  // One feedback line per plate, at the foot of the act it reports on
  // (ADR 0066). Before this the three acts shared the one line on the reboot
  // card, so pressing Upload at the top of the surface answered 900 px below
  // it, off the screen at the bench's own resolution.
  const feedback = document.getElementById("fw-feedback");
  const fsFeedback = document.getElementById("fs-feedback");
  const rebootFeedback = document.getElementById("fw-reboot-feedback");

  // The Dome Controller's firmware, a section the dome draws and serves
  // (data/dome_loader.js); nothing shows until a dome that serves sections is
  // heard.
  const domeCard = document.getElementById("dome-firmware-card");
  if (domeCard && window.PADome) {
    window.PADome.mountSection(domeCard, { section: "firmware", heading: "Dome Controller firmware" });
  }

  if (!fileInput || !uploadButton || !rebootButton || !progressWrap || !progressBar || !progressStatus || !feedback) {
    return;
  }

  // The page's one upload is the update flow's (data/update_flow.js): the
  // dome's section takes it too, so neither starts while the other runs.
  const uploadInProgress = () => window.PAUpdateFlow.holder() !== "";

  // Called with true only once the upload is claimed.
  const setUploadBusy = (busy) => {
    if (!busy) window.PAUpdateFlow.release();
    uploadButton.disabled = busy;
    rebootButton.disabled = busy;
    if (uploadFsButton) uploadFsButton.disabled = busy;
  };

  // A bar that cannot measure anything says so by moving rather than by
  // claiming a number. fetch() reports no upload progress (see doUpload), so
  // the 50% this drew was a figure nothing had measured - and a builder
  // watching a stuck half-full bar cannot tell a working upload from a dead
  // one. The sweep is the honest form of the same "something is happening".
  const setIndeterminate = (bar, on) => {
    if (!bar) return;
    bar.classList.toggle("indeterminate", on);
    if (on) bar.style.width = "";
  };

  const flashSuccess = sessionStorage.getItem('ota_flash_success');
  if (flashSuccess) {
    sessionStorage.removeItem('ota_flash_success');
    const isFilesystem = flashSuccess === 'filesystem';
    const target = isFilesystem ? (fsFeedback || feedback) : feedback;
    target.textContent = `${isFilesystem ? 'Filesystem' : 'Firmware'} updated successfully.`;
    target.classList.add('success');
  }

  // The wait itself is the shared update flow's (data/update_flow.js), which
  // the dome firmware's Update page uses too; the words are this page's.
  const waitForReconnect = (feedbackEl, statusEl, flashType, onTimeout) => {
    window.PAUpdateFlow.waitForRestart("", {
      waiting: () => {
        if (statusEl) statusEl.textContent = "Waiting for device to reboot…";
      },
      attempt: (left) => {
        if (statusEl) statusEl.textContent = `Reconnecting… (${left} attempts left)`;
      },
      back: () => {
        if (statusEl) statusEl.textContent = "Device is back online.";
        if (feedbackEl) feedbackEl.textContent = "Upload complete — reloading page.";
        sessionStorage.setItem('ota_flash_success', flashType || 'firmware');
        window.setTimeout(() => window.location.reload(), 1200);
      },
      gaveUp: () => {
        if (statusEl) statusEl.textContent = "Device did not reconnect. Refresh manually.";
        if (typeof onTimeout === "function") onTimeout();
      },
    });
  };

  const postReboot = async () => {
    const target = rebootFeedback || feedback;
    if (!window.PAApi) {
      target.textContent = "API helper unavailable";
      return;
    }
    if (uploadInProgress()) {
      target.textContent = "Upload in progress — reboot is temporarily blocked.";
      return;
    }
    target.textContent = "Requesting reboot...";
    try {
      await window.PAApi.postForm("/api/reboot", {});
      target.textContent = "Reboot requested.";
    } catch (error) {
      target.textContent = `Reboot failed: ${window.PAApi.messageFor(error)}`;
    }
  };

  // The upload is the shared update flow's (data/update_flow.js). fetch()
  // reports no upload progress, so the bar shows an indeterminate busy state
  // and the answer reports completion or failure.
  const doUpload = async (url, field, file, onSuccess, onFailure) => {
    const answer = await window.PAUpdateFlow.upload("", url, field, file);
    if (answer.ok) {
      onSuccess();
    } else {
      onFailure(answer.error);
    }
  };

  // The chosen file's own identity, read before anything is sent
  // (data/update_flow.js): its version, or that it is the dome's firmware.
  const checkFile = async () => {
    const file = fileInput.files && fileInput.files[0];
    if (!file) return null;
    const verdict = await window.PAUpdateFlow.checkFirmware(file, "protor2");
    if (verdict.say) {
      feedback.className = verdict.ok ? "feedback" : "feedback error";
      feedback.textContent = verdict.say;
    }
    return verdict;
  };
  fileInput.addEventListener("change", checkFile);

  const uploadFirmware = async () => {
    const file = fileInput.files && fileInput.files[0];
    if (!file) {
      feedback.textContent = "Select a .bin file first.";
      return;
    }
    if (uploadInProgress()) {
      feedback.textContent = "Another upload is already in progress.";
      return;
    }
    const verdict = await checkFile();
    if (!verdict.ok) {
      feedback.className = "feedback error";
      feedback.textContent = `${verdict.say} Nothing was sent.`;
      return;
    }

    const upload = await window.PAOverlay.ask({
      title: "Upload this firmware?",
      body: "The droid restarts into it. Keep the power on until this page reloads.",
      yes: "Upload it",
      yesIcon: "upload-outline",
      no: "Not now",
      danger: true,
      near: uploadButton,
    });
    if (!upload) {
      feedback.textContent = "Firmware upload canceled.";
      return;
    }
    if (!window.PAUpdateFlow.claim("body firmware")) {
      feedback.textContent = "Another upload is already in progress.";
      return;
    }

    progressWrap.classList.remove("hidden");
    setIndeterminate(progressBar, true);
    progressStatus.textContent = "Uploading...";
    feedback.className = "feedback";
    feedback.textContent = `Uploading ${file.name}...`;

    setUploadBusy(true);
    doUpload("/upload/firmware", "firmware", file, () => {
      setIndeterminate(progressBar, false);
      progressBar.style.width = "100%";
      waitForReconnect(feedback, progressStatus, 'firmware', () => setUploadBusy(false));
    }, (errorMessage) => {
      setUploadBusy(false);
      progressStatus.textContent = "Upload failed";
      feedback.textContent = errorMessage || "Upload failed.";
      setIndeterminate(progressBar, false);
      progressBar.style.width = "0%";
      progressWrap.classList.add("hidden");
    });
  };

  const uploadFilesystem = async () => {
    const target = fsFeedback || feedback;
    const file = fsFile && fsFile.files && fsFile.files[0];
    if (!file) {
      target.textContent = "Select a filesystem .bin file first.";
      return;
    }
    if (uploadInProgress()) {
      target.textContent = "Another upload is already in progress.";
      return;
    }

    const upload = await window.PAOverlay.ask({
      title: "Upload this filesystem?",
      body: "The web UI is replaced and the droid restarts. Keep the power on until this page reloads.",
      yes: "Upload it",
      yesIcon: "upload-outline",
      no: "Not now",
      danger: true,
      near: uploadFsButton,
    });
    if (!upload) {
      target.textContent = "Filesystem upload canceled.";
      return;
    }
    if (!window.PAUpdateFlow.claim("body filesystem")) {
      target.textContent = "Another upload is already in progress.";
      return;
    }

    if (fsProgressWrap) fsProgressWrap.classList.remove("hidden");
    setIndeterminate(fsProgressBar, true);
    if (fsProgressStatus) fsProgressStatus.textContent = "Uploading...";
    target.className = "feedback";
    target.textContent = `Uploading filesystem ${file.name}...`;

    setUploadBusy(true);
    doUpload("/upload/filesystem", "filesystem", file, () => {
      setIndeterminate(fsProgressBar, false);
      if (fsProgressBar) fsProgressBar.style.width = "100%";
      waitForReconnect(target, fsProgressStatus, 'filesystem', () => setUploadBusy(false));
    }, (errorMessage) => {
      setUploadBusy(false);
      if (fsProgressStatus) fsProgressStatus.textContent = "Upload failed";
      target.textContent = errorMessage || "Filesystem upload error.";
      setIndeterminate(fsProgressBar, false);
      if (fsProgressBar) fsProgressBar.style.width = "0%";
      if (fsProgressWrap) fsProgressWrap.classList.add("hidden");
    });
  };

  uploadButton.addEventListener("click", uploadFirmware);
  rebootButton.addEventListener("click", postReboot);
  if (uploadFsButton) uploadFsButton.addEventListener("click", uploadFilesystem);
})();
