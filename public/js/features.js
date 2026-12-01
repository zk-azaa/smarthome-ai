// Logika halaman fitur: lampu, water tank, water cannon, CCTV, akses.
// Perintah perangkat dikirim melalui API lokal STB ke MQTT.
(() => {
  "use strict";

  const CFG = window.SMART_HOME_CONFIG || {};
  const PINS = CFG.PINS || {};
  const CAMERAS = CFG.CAMERAS || {};

  const $ = (id) => document.getElementById(id);
  const bind = (id, handler) => $(id)?.addEventListener("click", handler);
  const isOn = (el) => el.getAttribute("aria-checked") === "true";
  const setSwitch = (el, on) => el?.setAttribute("aria-checked", String(!!on));

  async function deviceCommand(type, payload = {}) {

    try {

      const response = await fetch("/api/device", {
        method: "POST",
        headers: {
          "Content-Type": "application/json",
          "Authorization": `Bearer ${localStorage.getItem("access_token") || ""}`
        },
        body: JSON.stringify({
          type,
          ...payload
        })
      });

      return await response.json();

    } catch (err) {

      console.error(err);

      return {
        success: false
      };

    }

  }

  
  // ---------------------------------------------------------------
  // Lampu
  // ---------------------------------------------------------------
  function initLamps() {
    const pins = PINS.lampu || [];
    const switches = [...document.querySelectorAll(".lamp-switch")];
    const states = switches.map(() => false);
    const masterText = $("lampMasterText");

    const lampIds = [
      "ruang_tamu",
      "kamar",
      "dapur",
      "teras"
    ];

    function renderLamps() {
      switches.forEach((el, i) => setSwitch(el, states[i]));
      if (masterText) masterText.textContent = states.some(Boolean) ? "MENYALA" : "OFF";
    }

    async function refreshLamps() {
      const result = await deviceCommand("status");
      if (result?.lamps) {
        result.lamps.forEach((lamp, i) => { if (i < states.length) states[i] = lamp.state === "on"; });
        renderLamps();
      }
    }

    async function setLamp(i, on) {
      const result = await deviceCommand("lamp", { lampId: lampIds[i], state: on ? "on" : "off" });
      if (result?.success) { states[i] = on; renderLamps(); }
      else alert(result?.message || "Perintah lampu gagal dikirim.");
    } 

    switches.forEach((el, i) =>
      el.addEventListener("click", () => setLamp(i, !states[i])),
    );
    refreshLamps();
    setInterval(() => { if (!document.hidden) refreshLamps(); }, 5000);

    bind("lampMasterOn", async () => {
      const result = await deviceCommand("all_lamps", { state: "on" });
      if (!result?.success) return alert(result?.message || "Perintah gagal.");
      states.forEach((_, i) => { states[i] = true; });
      renderLamps();
    });

    bind("lampMasterOff", async () => {
      const result = await deviceCommand("all_lamps", { state: "off" });
      if (!result?.success) return alert(result?.message || "Perintah gagal.");
      states.forEach((_, i) => { states[i] = false; });
      renderLamps();
    });

    // Jadwal: hanya tampilan, belum dijalankan oleh firmware lokal.
    const days = [...document.querySelectorAll(".day")];
    days.forEach((d) =>
      d.addEventListener("click", () => d.classList.toggle("selected")),
    );

    const status = $("scheduleStatus");
    let scheduleOn = false;

    bind("scheduleToggle", () => {
      scheduleOn = !scheduleOn;
      setSwitch($("scheduleToggle"), scheduleOn);
      status.textContent = scheduleOn
        ? "Jadwal aktif di tampilan ini; penyimpanan perangkat belum dikonfigurasi."
        : "Jadwal dinonaktifkan.";
    });

    bind("saveSchedule", () => {
      const picked = days
        .filter((d) => d.classList.contains("selected"))
        .map((d) => d.textContent);
      status.textContent =
        `Jadwal ${$("startTime").value}–${$("endTime").value} disimpan di tampilan. ` +
        `Hari: ${picked.join(", ") || "belum dipilih"}.`;
    });
  }

  // // ---------------------------------------------------------------
  // // Water tank (simulasi sampai pin sensor/relay dikonfigurasi)
  // // ---------------------------------------------------------------
  // function initTank() {
  //   const slider = $("tankLevel");
  //   const autoSwitch = $("tankAuto");
  //   const autoStatus = $("tankAutoStatus");
  //   let pumpOn = false;

  //   async function refreshTank() {

  //     const res = await fetch("/api/tank");
  //     const data = await res.json();

  //     const v = data.level;

  //     $("tankPercent").textContent = `${v}%`;

  //     $("tankLiters").textContent =
  //         `${Math.round(v * 10)} L / 1.000 L`;

  //     $("tankRing").style.background =
  //         `conic-gradient(#39baff 0 ${v}%, #2a3c56 ${v}% 100%)`;

  //     $("tankStatus").textContent =
  //         v < 20 ? "Rendah" :
  //         v > 90 ? "Penuh" :
  //         "Normal";
  //   }

  //   function setPump(on) {
  //     pumpOn = on;
  //     $("pumpStatus").textContent = on ? "ON (simulasi)" : "OFF";
  //     $("pumpOn").classList.toggle("active", on);
  //     $("pumpOff").classList.toggle("active", !on);
  //   }

  //   function runAutomation() {
  //     const level = Number(slider.value);
  //     const low = Number($("tankLow").value);
  //     const high = Number($("tankHigh").value);

  //     if (low >= high) {
  //       autoStatus.textContent =
  //         "Batas minimum harus lebih kecil dari batas maksimum.";
  //       return;
  //     }
  //     if (level <= low) setPump(true);
  //     else if (level >= high) setPump(false);
  //     autoStatus.textContent = `Otomatisasi simulasi: pompa ${pumpOn ? "ON" : "OFF"}.`;
  //   }

  //   function updateTank() {
  //     const v = Number(slider.value);
  //     $("tankPercent").textContent = `${v}%`;
  //     $("tankLiters").textContent = `${Math.round(v * 10)} L / 1.000 L`;
  //     $("tankRing").style.background =
  //       `conic-gradient(#39baff 0 ${v}%,#2a3c56 ${v}% 100%)`;
  //     $("tankStatus").textContent =
  //       v < 20 ? "Rendah" : v > 90 ? "Penuh" : "Normal";
  //     if (isOn(autoSwitch)) runAutomation();
  //   }

  //   slider.addEventListener("input", updateTank);
  //   bind("pumpOn", () => setPump(true));
  //   bind("pumpOff", () => setPump(false));
  //   bind("tankAuto", () => {
  //     const on = !isOn(autoSwitch);
  //     setSwitch(autoSwitch, on);
  //     autoStatus.textContent = on
  //       ? "Otomatisasi simulasi aktif."
  //       : "Otomatisasi nonaktif.";
  //     if (on) runAutomation();
  //   });

  //   refreshTank();
  //   setInterval(refreshTank, 2000);
  // }

  // ---------------------------------------------------------------
  // Water cannon: joystick -> servo X/Y
  // ---------------------------------------------------------------
  function initCannon() {
    const pad = $("joystick");
    const knob = $("joyKnob");
    const RADIUS = 68; // jarak maksimum knob (px)
    const SEND_INTERVAL_MS = 130; // batasi frekuensi perintah joystick MQTT

    let x = 90;
    let y = 90;
    let dragging = false;
    let lastSent = 0;

    
    function render({ send = true } = {}) {
      $("servoX").textContent = `${Math.round(x)}°`;
      $("servoY").textContent = `${Math.round(y)}°`;
      knob.style.transform = `translate(${((x - 90) / 90) * RADIUS}px,${((90 - y) / 90) * RADIUS}px)`;

      const now = Date.now();
          if (send && now - lastSent > SEND_INTERVAL_MS) {
        lastSent = now;

        deviceCommand("cannon", {
          x: Math.round(x),
          y: Math.round(y)
        });
      }
    }

    function moveKnob(e) {
      const rect = pad.getBoundingClientRect();
      let dx = e.clientX - (rect.left + rect.width / 2);
      let dy = e.clientY - (rect.top + rect.height / 2);
      const dist = Math.hypot(dx, dy);
      if (dist > RADIUS) {
        dx = (dx / dist) * RADIUS;
        dy = (dy / dist) * RADIUS;
      }
      x = Math.max(0, Math.min(180, 90 + (dx / RADIUS) * 90));
      y = Math.max(0, Math.min(180, 90 - (dy / RADIUS) * 90));
      render();
    }

    pad.addEventListener("pointerdown", (e) => {
      dragging = true;
      pad.setPointerCapture(e.pointerId);
      moveKnob(e);
    });
    pad.addEventListener("pointermove", (e) => dragging && moveKnob(e));
    pad.addEventListener("pointerup", () => (dragging = false));
    pad.addEventListener("pointercancel", () => (dragging = false));

    bind("centerCannon", () => {
      x = 90;
      y = 90;
      lastSent = 0; // pastikan posisi tengah langsung terkirim
      render();
    });

    // Aliran air (pin belum dikonfigurasi -> hanya UI)
    let waterOn = false;
    const waterBtn = $("waterToggle");
    waterBtn.addEventListener("click", async () => {
      waterOn = !waterOn;
      waterBtn.textContent = waterOn ? "MATIKAN AIR" : "NYALAKAN AIR";
      waterBtn.classList.toggle("danger", waterOn);
      $("waterState").textContent = waterOn ? "ON (UI)" : "OFF";

      const result = await deviceCommand(
        "lamp",
        {
          lampId: "water_cannon",
          state: waterOn ? "on" : "off"
        }
      );

      const ok = result.success;

      if (PINS.waterCannon && !ok)
        $("waterState").textContent = "Gagal mengirim perintah";
    });

    let autoOn = false;
    bind("cannonAuto", () => {
      autoOn = !autoOn;
      setSwitch($("cannonAuto"), autoOn);
      $("cannonAutoText").textContent = autoOn
        ? "Otomatisasi UI aktif (belum ada aturan perangkat)."
        : "Otomatisasi nonaktif.";
    });

    if (CAMERAS.waterCannon) {
      const cam = $("cannonCamera");
      cam.style.backgroundImage = `url("${CAMERAS.waterCannon}")`;
      cam.style.backgroundSize = "cover";
      cam.querySelector(".camlabel").textContent = "CAMERA STREAM";
    }

    
  }
  

  // ---------------------------------------------------------------
  // CCTV: pilihan layout 1x1 / 2x2
  // ---------------------------------------------------------------
  function initCctv() {
    $("cctvLayout").addEventListener("change", (e) => {
      const single = e.target.value === "1";
      document.querySelectorAll(".cctv-tile").forEach((tile, i) => {
        tile.style.display = single && i > 0 ? "none" : "grid";
      });
      $("cctvGrid").style.gridTemplateColumns = single
        ? "1fr"
        : "repeat(2,1fr)";
    });
  }

  // ---------------------------------------------------------------
  // Akses & RFID (terhubung ke ESP + Arduino Mega lewat /api/access)
  // ---------------------------------------------------------------
  function initAccess() {
    const POLL_MS = 3000;
    const cards = [...document.querySelectorAll(".access-card")];
    let online = false;

    const log = (text) => ($("accessLog").textContent = text);

    async function accessApi(path, body) {
      const token = localStorage.getItem("access_token") || "";
      const response = await fetch(`/api/access${path}`, {
        method: body ? "POST" : "GET",
        headers: {
          Authorization: `Bearer ${token}`,
          ...(body ? { "Content-Type": "application/json" } : {}),
        },
        body: body ? JSON.stringify(body) : undefined,
      });

      if (response.status === 401) {
        localStorage.removeItem("access_token");
        location.href = "/login.html";
        throw new Error("Sesi berakhir, silakan login ulang.");
      }

      const data = await response.json().catch(() => ({}));

      if (!response.ok || !data.success) {
        throw new Error(data.error || "Permintaan gagal.");
      }

      return data;
    }

    function renderLock(card, locked) {
      const btn = card.querySelector(".lock-btn");
      card.querySelector(".lockstate").textContent = locked
        ? "TERKUNCI"
        : "TERBUKA";
      btn.textContent = locked ? "UNLOCK" : "LOCK";
      btn.classList.toggle("danger", !locked);
      btn.classList.toggle("primary", locked);
    }

    function renderOffline(reason) {
      const text =
        reason === "mega" ? "Arduino Mega tidak merespons" : "Perangkat offline";
      $("accessPill").textContent = text;
      $("deviceStatus").textContent = `● ${text}`;
      cards.forEach((card) => {
        card.querySelector(".lockstate").textContent = "TIDAK TERHUBUNG";
        card.querySelector(".lock-btn").disabled = true;
      });
      $("rfidModeText").textContent = "Status RFID tidak diketahui.";
    }

    function renderHistory(history = []) {
      if (!history.length) {
        log("Belum ada aktivitas.");
        return;
      }

      log(
        history
          .slice(0, 6)
          .map((item) => {
            const time = item.at
              ? new Date(item.at).toLocaleTimeString("id-ID", {
                  hour: "2-digit",
                  minute: "2-digit",
                  second: "2-digit",
                })
              : "--:--:--";
            return `${time} · ${item.text}`;
          })
          .join("\n"),
      );
    }

    function render(data) {
      online = data.online;
      renderHistory(data.history);

      if (!online) {
        renderOffline(data.reason);
        return;
      }

      $("accessPill").textContent = "Terhubung";
      $("deviceStatus").textContent = "● Perangkat online";

      cards.forEach((card) => {
        card.querySelector(".lock-btn").disabled = false;
        renderLock(card, !data.doors[card.dataset.doorId]);
      });

      if (data.rfidBlocked !== null) {
        setSwitch($("rfidLockMode"), data.rfidBlocked);
        $("rfidModeText").textContent = data.rfidBlocked
          ? "RFID diblokir oleh mode kunci."
          : "RFID diizinkan, kartu terdaftar bisa membuka akses.";
      }
    }

    async function refresh() {
      try {
        render(await accessApi(""));
      } catch (err) {
        console.error(err);
        $("accessPill").textContent = "Server error";
        $("deviceStatus").textContent = "● Gagal membaca status";
      }
    }

    // Kirim perintah, lalu baca status asli dari perangkat (bukan menebak di UI)
    async function send(path, body, pendingText) {
      log(pendingText);
      try {
        await accessApi(path, body);
        setTimeout(refresh, 1200);
      } catch (err) {
        log(err.message);
      }
    }

    cards.forEach((card) => {
      const btn = card.querySelector(".lock-btn");

      btn.addEventListener("click", async () => {
        if (!online) return;

        const willUnlock = btn.textContent === "UNLOCK";
        btn.disabled = true;

        await send(
          "/door",
          { door: card.dataset.doorId, open: willUnlock },
          `${card.dataset.door}: mengirim perintah ${willUnlock ? "buka" : "kunci"}…`,
        );
      });
    });

    bind("rfidLockMode", () => {
      if (!online) return;

      const blocked = !isOn($("rfidLockMode"));
      send(
        "/rfid-mode",
        { blocked },
        "Mengubah mode kunci RFID…",
      );
    });

    bind("rfidTest", refresh);

    bind("lockAll", () => {
      if (!online) return;

      send("/lock-all", {}, "Mengirim perintah kunci semua…");
    });

    refresh();
    setInterval(() => {
      if (!document.hidden) refresh();
    }, POLL_MS);
  }

  // ---------- Jalankan sesuai halaman ----------
  if ($("lampList")) initLamps();
  // if ($("tankLevel")) initTank();
  if ($("joystick")) initCannon();
  if ($("cctvLayout")) initCctv();
  if ($("accessGrid")) initAccess();
})();
