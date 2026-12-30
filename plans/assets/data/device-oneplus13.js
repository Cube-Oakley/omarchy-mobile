/* Stock observations are reference evidence, not Linux support claims. */
HW.oneplus13 = {
  blurb: "October 2026 development build. Working means the named function passed on the CPH2655. Read the notes for limits. The camera guide covers CAMSS with libcamera "
       + "and the OnePlus HAL with stock photo processing. Source only. The boot layout differs from Omamobile.",
  sections: [
    {
      id: "platform", title: "Boot, compute & recovery",
      items: [
        { n: "Native Linux boot", s: "ok", cap: "boot", note: "Repeated boots to Arch and the Adreno desktop on a dedicated CPH2655. Linux used boot_a. Omamobile reserves this slot for Android. See the porting notes before using these sources.", ref: "devices/oneplus13/docs/omamobile.md" },
        { n: "UFS storage", s: "ok", cap: "storage", note: "All six UFS logical units enumerated. The ext4 root on userdata passed remount and write checks. Recreating that layout erases user data.", ref: "devices/oneplus13/docs/recovery.md" },
        { n: "Oryon CPU cores", s: "ok", cap: "cpu", note: "All eight Oryon cores came online. The skin temperature guard constrains the available clocks.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "CPU frequency scaling", s: "partial", cap: "cpufreq", note: "SCMI provided both frequency domains. Longer thermal and charging runs are still needed.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Adreno 830", s: "ok", cap: "gpu", note: "Adreno 830 accelerated the desktop, viewfinder and image processing. An early GPU hang did not recur in 90 later 240 fps tests.", ref: "devices/oneplus13/docs/camera.md" },
        { n: "Recovery", s: "partial", cap: "recovery", note: "A tested backup and restore path returned the development handset to stock. No images are distributed.", ref: "devices/oneplus13/docs/recovery.md" }
      ]
    },
    {
      id: "display", title: "Display & input",
      items: [
        { n: "1440 × 3168 LTPO panel", s: "ok", cap: "display", note: "The mainline panel driver controlled scanout, sleep, wake and always-on display. HDR and color need more testing.", ref: "devices/oneplus13/docs/display-mainline.md" },
        { n: "120 Hz refresh", s: "ok", cap: "refresh", note: "The panel dropped to 1 Hz when idle and returned to 120 Hz with new content.", ref: "devices/oneplus13/docs/display-mainline.md" },
        { n: "Manual brightness control", s: "ok", cap: "brightness", note: "Panel brightness control worked. Automatic brightness and low-light flicker still need verification.", ref: "devices/oneplus13/docs/display-mainline.md" },
        { n: "Touchscreen", s: "ok", cap: "touch", note: "Touch input, rotation and presses over the fingerprint reader worked in the shell. Wet and glove modes remain untested.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Power, volume and alert slider", s: "partial", cap: "buttons", note: "Power and volume keys worked. The Hall sensor reported the alert slider state. Check every physical position.", ref: "devices/oneplus13/docs/controls.md" },
        { n: "Haptics", s: "partial", cap: "haptics", note: "The native driver produced short pulses. A later fix stopped the motor across suspend. Strength and patterns need validation.", ref: "devices/oneplus13/docs/hardware-support.md" }
      ]
    },
    {
      id: "power", title: "Power & thermals",
      items: [
        { n: "Battery gauge", s: "ok", cap: "battery", note: "The ADSP and PMIC GLINK supplied charge, temperature and health readings.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Wired charging", s: "partial", cap: "charging", note: "Plug and unplug transitions worked. The USB guard also implements a configurable charge limit. A full charging cycle remains to be checked.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "SUPERVOOC fast charging", s: "no", cap: "fastcharge", note: "Negotiation, thermal protection and taper unvalidated." },
        { n: "Wireless charging", s: "no", cap: "wireless", note: "Not tested under Linux." },
        { n: "Thermal sensing and throttling", s: "partial", cap: "thermal", note: "TSENS, PMIC temperature and board thermistors supplied readings. The phone used thermal guards. More sustained testing is needed.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Suspend and resume", s: "partial", cap: "suspend", note: "Regular screen-off suspend and resume worked with the memory power floor held. Network firmware sometimes failed on wake.", ref: "devices/oneplus13/docs/power.md" },
        { n: "Deep idle", s: "partial", cap: "deepsleep", note: "Experiments reached lower DDR and CX power states but exposed resets and mobile-data modem crashes. Keep the conservative power settings.", ref: "devices/oneplus13/docs/power.md" },
        { n: "RTC clock", s: "partial", note: "RTC restoration, time sync and timed wake were tested. Long-term drift needs measurement.", ref: "devices/oneplus13/docs/rtc.md" },
        { n: "Power off", s: "ok", cap: "poweroff", note: "The outer initramfs unmounted the root filesystem and shut down the phone. A subsequent normal boot passed.", ref: "devices/oneplus13/docs/recovery.md" }
      ]
    },
    {
      id: "connectivity", title: "Connectivity",
      items: [
        { n: "USB networking", s: "ok", cap: "usbnet", note: "USB 2 gadget Ethernet and serial supported development, diagnostics and SSH.", ref: "devices/oneplus13/docs/recovery.md" },
        { n: "USB host", s: "no", cap: "usbhost", note: "Role switching and peripherals unvalidated." },
        { n: "USB-C display output", s: "no", cap: "dp", note: "Not tested under Linux." },
        { n: "Wi-Fi", s: "partial", cap: "wifi", note: "5 GHz association, transfers and reconnect worked. A 2.4 GHz hotspot shared cellular data. Resume and the 5 GHz hotspot still have issues.", ref: "devices/oneplus13/docs/wireless.md" },
        { n: "Bluetooth", s: "partial", cap: "bluetooth", note: "Pairing, retained BLE and classic audio links, playback controls and cover art worked. Hands-free calls need more testing.", ref: "devices/oneplus13/docs/bluetooth.md" },
        { n: "Cellular data with a physical SIM", s: "ok", cap: "cellular", note: "A slot-1 SIM registered on LTE and 5G. HTTPS over cellular worked. Multiple networks, eSIM and dual SIM need coverage.", ref: "devices/oneplus13/docs/modem.md" },
        { n: "SMS", s: "ok", cap: "sms", note: "Outgoing and incoming SMS plus incoming picture messages worked. Outgoing MMS needs testing.", ref: "devices/oneplus13/docs/modem.md" },
        { n: "Voice calls", s: "partial", cap: "calls", note: "A VoLTE call carried two-way audio over the earpiece and microphone. Speakerphone uplink, incoming calls and call quality need verification.", ref: "devices/oneplus13/docs/voice-calls.md" },
        { n: "GNSS position fix", s: "ok", cap: "gps", note: "QMI LOC produced an indoor fix and NMEA output. GeoClue received the fix. Check app permissions and tracking outdoors.", ref: "devices/oneplus13/docs/gnss.md" },
        { n: "NFC", s: "partial", cap: "nfc", note: "The SN220 NCI controller initialized and accepted discovery commands. Physical tag exchange is unverified.", ref: "devices/oneplus13/docs/controls.md" },
        { n: "IR blaster", s: "partial", note: "The native LIRC transmitter sent timed NEC commands. Test with an actual receiver.", ref: "devices/oneplus13/docs/controls.md" }
      ]
    },
    {
      id: "audio", title: "Audio",
      items: [
        { n: "Speakers", s: "partial", cap: "speaker", note: "Stereo playback was heard through both speakers. Speaker protection and sustained levels still need validation.", ref: "devices/oneplus13/docs/audio.md" },
        { n: "Earpiece", s: "ok", cap: "earpiece", note: "The earpiece played call audio on the two-way VoLTE test.", ref: "devices/oneplus13/docs/voice-calls.md" },
        { n: "Microphones", s: "partial", cap: "mic", note: "Local recording, microphone input during video and call uplink worked. Test all routes and noise suppression.", ref: "devices/oneplus13/docs/audio.md" },
        { n: "USB-C headset", s: "no", cap: "headset", note: "Not tested under Linux." }
      ]
    },
    {
      id: "camera-sensors", title: "Cameras & sensors",
      items: [
        { n: "Main, ultrawide and 3× telephoto capture", s: "ok", cap: "camera-rear", note: "LYT-808, LYT-600 and S5KJN5 delivered frames. The stock path also produced HDR, Night, Hi-Res and AI-assisted 120× photos. The fix for a white preview costs some 2–3× photo detail. Image quality needs more comparison.", ref: "devices/oneplus13/docs/camera.md" },
        { n: "Front camera", s: "ok", cap: "camera-front", note: "The IMX615 delivered frames through libcamera and captured photos and video through the stock stack.", ref: "devices/oneplus13/docs/camera.md" },
        { n: "Video and stabilization", s: "partial", note: "Short 1080p and 4K recordings at 30 and 60 fps and 8K HEVC at 30 fps worked. Slow motion reached 120, 240 and 480 fps in short clips. Long recordings still need testing.", ref: "devices/oneplus13/docs/camera.md" },
        { n: "Flash and torch", s: "partial", cap: "flash", note: "The stock HAL controlled pre-flash, automatic and forced flash, and video torch. Check exposure under varied lighting.", ref: "devices/oneplus13/docs/camera.md" },
        { n: "BMI26x accelerometer and gyroscope", s: "partial", cap: "motion", note: "Native SSC/FastRPC motion streams work. Portrait and landscape axis measurements establish the rotation mapping. A handset test confirmed the shared rotate button and transformed touch. Gyro accuracy and suspend/resume remain unvalidated." },
        { n: "Compass", s: "partial", cap: "compass", note: "Native SSC delivered 16 heading samples. Calibration, orientation and physical validation pending." },
        { n: "Front and rear ambient light", s: "partial", cap: "light", note: "Front lux and rear RGB, spectral and flicker samples were received. Calibration and auto-brightness still need checking.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Proximity", s: "partial", cap: "proximity", note: "The sensor exposed proximity state through iio-sensor-proxy. In-call screen blanking and wake remain to be checked.", ref: "devices/oneplus13/docs/hardware-support.md" },
        { n: "Fingerprint enrollment and matching", s: "ok", cap: "fingerprint", note: "Goodix enrollment and matching survived service and phone restarts. Verify PIN persistence, lockout and suspend.", ref: "devices/oneplus13/docs/fingerprint-plan.md" }
      ]
    },
    {
      id: "absent", title: "Not present",
      items: [
        { n: "3.5 mm audio jack", s: "absent", note: "Wired audio uses USB-C." }
      ]
    }
  ]
};
