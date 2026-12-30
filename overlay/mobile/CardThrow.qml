import QtQml

// The motion of a card thrown off the switcher. It leaves at the finger's
// release speed: starting from rest (InCubic) stalled the card for about
// 80 ms after a quick flick before it accelerated away.
QtObject {
    // distance: pixels left to travel; velocity: release speed in pixels a
    // second (0 when the finger had stopped). The curve is a cubic in time
    // whose starting slope is the launch speed: the release speed, but at
    // least 2500 px/s, so a slow release or a stopped finger still sends it
    // off briskly (it started from rest and took up to 320 ms before,
    // October 21). It takes twice the time the launch speed would, between
    // 140 and 260 ms: easing out after a flick.
    function curve(distance, velocity) {
        const span = Math.max(1, distance);
        const launch = Math.max(2.5, Math.max(0, velocity || 0) / 1000);
        const duration = Math.max(140, Math.min(260, 2 * span / launch));
        const start = Math.min(2.5, launch * duration / span);
        const end = Math.max(0.5, 3 - start);
        return {duration: Math.round(duration), bezier: [1 / 3, start / 3, 2 / 3, 1 - end / 3, 1, 1]};
    }
}
