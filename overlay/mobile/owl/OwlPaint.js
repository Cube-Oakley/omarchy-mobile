.pragma library
.import "OwlShared.js" as OwlShared
// Draws an OWL Canvas's drawing calls (owl.mjs's draw ops) on a QML
// Canvas's Context2D. Coordinates are dp, which are the item's own pixels
// here; angles are degrees with 0 at 12 o'clock, clockwise, as on a clock.

var DEG = Math.PI / 180;

// A paint: a color string or a gradient {type, x0, y0, x1, y1 | cx, cy, r, colors}.
function style(ctx, paint) {
    if (paint === null || paint === undefined) return null;
    if (typeof paint === "string") return OwlShared.css(paint);
    var colors = paint.colors || [];
    var g = paint.type === "radial"
        ? ctx.createRadialGradient(paint.cx, paint.cy, 0, paint.cx, paint.cy, Math.max(0.01, paint.r))
        : ctx.createLinearGradient(paint.x0, paint.y0, paint.x1, paint.y1);
    if (colors.length === 1) g.addColorStop(0, OwlShared.css(colors[0]));
    for (var i = 0; i < colors.length; i++)
        g.addColorStop(colors.length > 1 ? i / (colors.length - 1) : 1, OwlShared.css(colors[i]));
    return g;
}

function fontString(size, bold, italic, weight, family) {
    var heavy = bold || (typeof weight === "number" && weight >= 600);
    return (italic ? "italic " : "") + (heavy ? "bold " : "") + Math.max(1, Math.round(size)) + "px \"" + family + "\"";
}

function strokeWith(ctx, paint, width, cap) {
    var st = style(ctx, paint);
    if (!st) return;
    ctx.strokeStyle = st;
    ctx.lineWidth = Math.max(0, width);
    ctx.lineCap = cap === "round" || cap === "square" ? cap : "butt";
    ctx.stroke();
}

function fillWith(ctx, paint) {
    var st = style(ctx, paint);
    if (!st) return;
    ctx.fillStyle = st;
    ctx.fill();
}

// ops: the drawing calls; env: {canvas, w, h, dpr, font(name) -> family,
// image(src) -> url, defaultFamily}. Errors in one call don't stop the rest.
function paint(ctx, ops, env) {
    ctx.reset();
    ctx.clearRect(0, 0, env.w, env.h);
    if (!ops) return;
    run(ctx, ops, env);
}

function run(ctx, ops, env) {
    for (var i = 0; i < ops.length; i++) {
        try {
            op(ctx, ops[i], env);
        } catch (e) {
            if (env.error) env.error("Canvas " + (ops[i] && ops[i].op) + ": " + e);
        }
    }
}

function op(ctx, o, env) {
    if (!o) return;
    switch (o.op) {
    case "rect":
        ctx.beginPath();
        if (o.radius > 0) ctx.roundedRect(o.x, o.y, o.w, o.h, o.radius, o.radius);
        else ctx.rect(o.x, o.y, o.w, o.h);
        if (o.fill) fillWith(ctx, o.fill);
        if (o.stroke) strokeWith(ctx, o.stroke, o.strokeWidth, o.cap);
        break;
    case "circle":
        ctx.beginPath();
        ctx.arc(o.cx, o.cy, Math.max(0, o.r), 0, 2 * Math.PI, false);
        if (o.fill) fillWith(ctx, o.fill);
        if (o.stroke) strokeWith(ctx, o.stroke, o.strokeWidth);
        break;
    case "arc":
        var a0 = (o.start - 90) * DEG;
        var a1 = (o.start - 90 + o.sweep) * DEG;
        if (o.fill) {
            // A filled arc is a pie slice.
            ctx.beginPath();
            ctx.moveTo(o.cx, o.cy);
            ctx.arc(o.cx, o.cy, Math.max(0, o.r), a0, a1, o.sweep < 0);
            ctx.closePath();
            fillWith(ctx, o.fill);
        }
        if (o.stroke) {
            ctx.beginPath();
            ctx.arc(o.cx, o.cy, Math.max(0, o.r), a0, a1, o.sweep < 0);
            strokeWith(ctx, o.stroke, o.strokeWidth, o.cap);
        }
        break;
    case "line":
        ctx.beginPath();
        ctx.moveTo(o.x1, o.y1);
        ctx.lineTo(o.x2, o.y2);
        strokeWith(ctx, o.color, o.strokeWidth, o.cap);
        break;
    case "path":
        var pts = o.points || [];
        if (pts.length < 2) break;
        ctx.beginPath();
        ctx.moveTo(pts[0][0], pts[0][1]);
        for (var i = 1; i < pts.length; i++) ctx.lineTo(pts[i][0], pts[i][1]);
        if (o.closed) ctx.closePath();
        ctx.lineJoin = "round";
        if (o.fill) fillWith(ctx, o.fill);
        if (o.stroke) strokeWith(ctx, o.stroke, o.strokeWidth, o.cap);
        break;
    case "text":
        drawText(ctx, o, env);
        break;
    case "image":
        drawImage(ctx, o, env);
        break;
    case "sprite":
        // Edges on whole device pixels, so neighbouring runs meet with no seam.
        var d = env.dpr || 1;
        var rects = o.rects || [];
        for (var r = 0; r < rects.length; r++) {
            var q = rects[r];
            var left = Math.round(q[0] * d) / d, top = Math.round(q[1] * d) / d;
            var right = Math.round((q[0] + q[2]) * d) / d, bottom = Math.round((q[1] + q[3]) * d) / d;
            var st = style(ctx, q[4]);
            if (!st) continue;
            ctx.fillStyle = st;
            ctx.fillRect(left, top, right - left, bottom - top);
        }
        break;
    case "translate":
        ctx.save();
        ctx.translate(o.x, o.y);
        run(ctx, o.children || [], env);
        ctx.restore();
        break;
    case "rotate":
        ctx.save();
        ctx.translate(o.cx, o.cy);
        ctx.rotate(o.deg * DEG);
        ctx.translate(-o.cx, -o.cy);
        run(ctx, o.children || [], env);
        ctx.restore();
        break;
    case "scale":
        ctx.save();
        ctx.translate(o.cx, o.cy);
        ctx.scale(o.sx, o.sy);
        ctx.translate(-o.cx, -o.cy);
        run(ctx, o.children || [], env);
        ctx.restore();
        break;
    case "clip":
        ctx.save();
        ctx.beginPath();
        ctx.rect(o.x, o.y, o.w, o.h);
        ctx.clip();
        run(ctx, o.children || [], env);
        ctx.restore();
        break;
    case "layer":
        ctx.save();
        ctx.globalAlpha = ctx.globalAlpha * Math.max(0, Math.min(1, o.alpha));
        run(ctx, o.children || [], env);
        ctx.restore();
        break;
    }
}

// y is the text's middle; align says which end of it x is.
function drawText(ctx, o, env) {
    var family = env.font(o.font);
    var pieces = o.spans ? o.spans : [{ text: o.text === null || o.text === undefined ? "" : String(o.text) }];
    var widths = [];
    var total = 0;
    var p, i;
    for (i = 0; i < pieces.length; i++) {
        p = pieces[i];
        ctx.font = fontString(p.fontSize || o.size, p.bold !== undefined ? p.bold : o.bold, p.italic !== undefined ? p.italic : o.italic,
                              p.fontWeight || o.fontWeight, p.font ? env.font(p.font) : family);
        widths.push(ctx.measureText(p.text || "").width);
        total += widths[i];
    }
    var x = o.align === "center" ? o.x - total / 2 : o.align === "end" ? o.x - total : o.x;
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    for (i = 0; i < pieces.length; i++) {
        p = pieces[i];
        ctx.font = fontString(p.fontSize || o.size, p.bold !== undefined ? p.bold : o.bold, p.italic !== undefined ? p.italic : o.italic,
                              p.fontWeight || o.fontWeight, p.font ? env.font(p.font) : family);
        ctx.fillStyle = OwlShared.css(p.color || o.color);
        ctx.fillText(p.text || "", x, o.y);
        x += widths[i];
    }
}

// An image is drawn once the canvas has loaded it; loading it asks for a
// repaint when done.
function drawImage(ctx, o, env) {
    var url = o.src ? env.image(o.src) : "";
    if (!url) return;
    var canvas = env.canvas;
    if (canvas.isImageLoaded(url)) {
        ctx.drawImage(url, o.x, o.y, o.w, o.h);
    } else if (!canvas.isImageLoading(url) && !canvas.isImageError(url)) {
        canvas.loadImage(url);
    }
}
