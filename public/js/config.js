
window.SMART_HOME_CONFIG = {
  PINS: {
    lampu: ["home/command/lamp/0", "home/command/lamp/1", "home/command/lamp/2", "home/command/lamp/3"],

    // Water Tank dikontrol melalui API server,
    // bukan langsung dari browser.
    pompaTangki: "tank/command/pump",
    autoPompa: "tank/command/auto",
    levelTangki: "tank/status",
    batasPompa: "tank/command/limits",

    waterCannon: null,
    waterCannonServoX: "home/command/servo/x",
    waterCannonServoY: "home/command/servo/y",
  },

  CAMERAS: {
    waterCannon: "/cam/waterCannon",
    cctv1: "",
    cctv2: "",
    cctv3: "",
    cctv4: "",
  },
};

// URL kamera dengan token autentikasi
window.camUrl = function (path) {
  if (!path) return "";

  const token = localStorage.getItem("access_token") || "";
  return `${path}?token=${encodeURIComponent(token)}`;
};
