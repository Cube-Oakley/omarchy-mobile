.pragma library
// Lays out an OWL tree the way omalauncher's Compose layout does, so a
// widget made there fits the same way here: Column and Row measure their
// children in order, each getting what the ones before it left; `weight`
// shares what is left after that; `fill` takes all a parent offers;
// `width`, `height` and `size` are fixed but never more than offered; and
// padding is inside a node's size. One synchronous pass from the root:
// measure() sizes every node (a Text gets its width before its height is
// read, so wrapped text is measured at the width it will have), place()
// positions them. A node is an OwlNode item; its `spec` says how it sizes.

var MAX_DP = 4000;

function num(v) {
    return typeof v === "number" && isFinite(v) ? v : null;
}

function padOf(v) {
    if (typeof v === "number" && v > 0) return [v, v, v, v];
    if (Array.isArray(v) && v.length === 2) return [v[0], v[1], v[0], v[1]];
    if (Array.isArray(v) && v.length === 4) return [v[0], v[1], v[2], v[3]];
    return [0, 0, 0, 0];
}

function has(props, name) {
    return Object.prototype.hasOwnProperty.call(props, name);
}

// How a node sizes, from its props, its kind and its parent's kind:
// precedence follows the order of omalauncher's modifiers (weight, fill,
// then size/width/height, then the kind's own default). parentHug: the
// node sits in a Column as wide as its content (owl 11, below).
function spec(node, parentKind, level, parentHug) {
    var p = node.props || {};
    var kind = node.type;
    var sized = has(p, "width") || has(p, "height") || has(p, "size") || has(p, "fill") || has(p, "weight");
    var s = {
        kind: kind, pad: padOf(p.padding), fillW: false, fillH: false, defFillW: false, defFillH: false,
        fixedW: null, fixedH: null, weight: 0, natural: null, offset: Array.isArray(p.offset) ? p.offset : null
    };
    // A Popup framed like a menu (no background or border of its own) has
    // the frame's 2 dp and 4 dp inside it, unless it sets its padding.
    if (kind === "Popup" && !has(p, "padding") && !has(p, "background") && !has(p, "border")) s.pad = [6, 6, 6, 6];
    if (p.fill === true) { s.fillW = true; s.fillH = true; }
    else if (p.fill === "width") s.fillW = true;
    else if (p.fill === "height") s.fillH = true;
    // size before width: Compose's size(n) fixes both, and a later width(w)
    // can't leave it.
    var size = num(p.size);
    var w = size !== null ? size : num(p.width);
    var h = size !== null ? size : num(p.height);
    if (w !== null) s.fixedW = Math.max(0, Math.min(MAX_DP, w));
    if (h !== null) s.fixedH = Math.max(0, Math.min(MAX_DP, h));
    var weight = num(p.weight);
    if (weight !== null && weight > 0 && (parentKind === "Row" || parentKind === "Column")) s.weight = weight;
    switch (kind) {
    case "Canvas": case "Shader": case "Terminal":
        if (!sized) { s.defFillW = true; s.defFillH = true; }
        break;
    case "Progress":
        if (!sized) { s.defFillW = true; s.natural = [0, 8]; }
        break;
    case "Sparkline":
        if (!sized) { s.defFillW = true; s.natural = [0, 48]; }
        break;
    case "Ring":
        if (!sized) s.natural = [64, 64];
        break;
    case "Slider":
        if (!sized) s.defFillW = true;
        // A weight or width sizes it across only; it keeps its height.
        if (!has(p, "height") && !has(p, "size") && !has(p, "fill")) s.natural = [0, 28];
        break;
    case "Input":
        if (!sized) s.defFillW = true;
        break;
    case "Text":
        // In a Column a Text takes the whole width; since owl 10 a Text in
        // a Row or Flow is as wide as its text, and since owl 11 one in a
        // Column that is as wide as its content.
        var hug = ((parentKind === "Row" || parentKind === "Flow") && level >= 10) || (parentKind === "Column" && !!parentHug);
        if (!has(p, "width") && !has(p, "weight") && !has(p, "fill") && !hug) s.defFillW = true;
        // As tall as that many lines at any font size (owl 11), never more than maxLines.
        var minLines = num(p.minLines);
        if (minLines !== null && minLines > 1) {
            var maxLines = num(p.maxLines);
            s.minLines = Math.floor(Math.min(minLines, maxLines !== null ? Math.max(1, maxLines) : minLines));
        }
        break;
    }
    // Since owl 11 a Column in a Row or Flow without width, weight or fill
    // is as wide as its content: its Texts are as wide as their text, as
    // they are in the Row, and so is a Column like it inside. Before, its
    // first Text took all the width the Row had left, and a row of
    // icon-over-label cells showed only the first.
    var lazy = (kind === "Column" || kind === "Grid") && p.lazy === true;
    var widthSized = has(p, "width") || has(p, "size") || has(p, "fill") || has(p, "weight");
    s.hug = kind === "Column" && !lazy && level >= 11 && !widthSized &&
            (parentKind === "Row" || parentKind === "Flow" || (parentKind === "Column" && !!parentHug));
    if (kind === "Column" || kind === "Popup") s.gap = num(p.gap) !== null ? p.gap : 4;
    else if (kind === "Row" || kind === "Flow") s.gap = num(p.gap) !== null ? p.gap : 8;
    else if (kind === "Grid") s.gap = num(p.gap) !== null ? p.gap : 6;
    else s.gap = 0;
    s.gap = Math.max(0, s.gap);
    s.align = typeof p.align === "string" ? p.align : "";
    s.justify = typeof p.justify === "string" ? p.justify : "";
    // A lazy Column or Grid (owl 11) scrolls, as omalauncher's lazy lists
    // do; reverse lists it from the end, its first item at the bottom.
    s.scroll = (kind === "Column" && p.scroll === true) || lazy;
    s.reverse = lazy && p.reverse === true;
    s.wrap = kind === "Flow" || (kind === "Row" && p.wrap === true);
    s.columns = kind === "Grid" ? Math.max(1, Math.min(12, Math.floor(num(p.columns) !== null ? p.columns : 2))) : 1;
    return s;
}

// The node's size for these constraints (maxH may be Infinity, in a
// scrolling Column); exactW/exactH: the parent decides (a weight).
function measure(n, maxW, maxH, exactW, exactH) {
    var s = n.spec;
    if (!s) { setSize(n, 0, 0); return; }
    var w = null, h = null;
    if (exactW) w = maxW;
    else if (s.fillW && isFinite(maxW)) w = maxW;
    else if (s.fixedW !== null) w = Math.min(s.fixedW, maxW);
    else if (s.defFillW && isFinite(maxW)) w = maxW;
    if (exactH) h = maxH;
    else if (s.fillH && isFinite(maxH)) h = maxH;
    else if (s.fixedH !== null) h = Math.min(s.fixedH, maxH);
    else if (s.defFillH && isFinite(maxH)) h = maxH;
    var pad = s.pad;
    var padH = pad[0] + pad[2], padV = pad[1] + pad[3];
    var innerW = Math.max(0, (w !== null ? w : maxW) - padH);
    var innerH = (h !== null ? h : maxH) - padV;
    if (isFinite(innerH)) innerH = Math.max(0, innerH);
    var content = contentSize(n, s, innerW, s.scroll ? Infinity : innerH, w !== null, h !== null);
    if (w === null) w = Math.min(content[0] + padH, maxW);
    if (h === null) h = Math.min(content[1] + padV, maxH);
    if (!isFinite(w)) w = content[0] + padH;
    if (!isFinite(h)) h = content[1] + padV;
    n.contentHeight = content[1] + padV;
    setSize(n, Math.max(0, w), Math.max(0, h));
}

function setSize(n, w, h) {
    n.mw = w;
    n.mh = h;
    n.width = w;
    n.height = h;
}

function contentSize(n, s, innerW, innerH, knownW, knownH) {
    switch (s.kind) {
    case "Column": case "Popup": return column(n, s, innerW, innerH);
    case "Row": return s.wrap ? flow(n, s, innerW, innerH) : row(n, s, innerW, innerH);
    case "Flow": return flow(n, s, innerW, innerH);
    case "Box": return box(n, innerW, innerH);
    case "Grid": return grid(n, s, innerW);
    case "Text": return text(n.textItem, innerW, knownW, 0, 0, s.minLines || 0);
    case "Button": return text(n.textItem, Math.max(0, innerW - 20), false, 20, 12);
    case "Input": return n.textItem ? [0, Math.ceil(n.textItem.implicitHeight) + 12] : [0, 28];
    case "Image": return image(n.imageItem, innerW, innerH, knownW, knownH);
    }
    return s.natural ? s.natural : [0, 0];
}

// A Text's lines at the width it gets: its own width when it has one,
// else as wide as its text up to what's offered; at least minLines tall.
function text(item, innerW, knownW, extraW, extraH, minLines) {
    if (!item) return [0, 0];
    var natural = Math.ceil(item.implicitWidth);
    var w = knownW ? innerW : Math.min(natural, innerW);
    item.width = w;
    var h = Math.ceil(item.implicitHeight);
    if (minLines > 1) {
        var lines = Math.max(1, item.lineCount || 1);
        h = Math.max(h, Math.ceil(item.implicitHeight / lines * minLines));
    }
    return [w + (extraW || 0), h + (extraH || 0)];
}

// An image fits what it's offered, keeping its shape; one side given, the
// other follows it.
function image(item, innerW, innerH, knownW, knownH) {
    if (!item || item.status !== 1 || !(item.implicitWidth > 0) || !(item.implicitHeight > 0)) return [0, 0];
    var iw = item.implicitWidth, ih = item.implicitHeight;
    if (knownW && !knownH) return [innerW, Math.min(innerH, innerW * ih / iw)];
    if (knownH && !knownW) return [Math.min(innerW, innerH * iw / ih), innerH];
    var scale = Math.min(1, innerW / iw, isFinite(innerH) ? innerH / ih : 1);
    return [iw * scale, ih * scale];
}

function column(n, s, innerW, innerH) {
    var kids = n.kids || [];
    var gap = s.gap;
    var used = 0, cross = 0, weights = 0, fixed = 0;
    var i, k;
    for (i = 0; i < kids.length; i++) {
        k = kids[i];
        if (k.spec && k.spec.weight > 0) { weights += k.spec.weight; continue; }
        var left = isFinite(innerH) ? Math.max(0, innerH - used) : Infinity;
        measure(k, innerW, left, false, false);
        used += k.mh + gap;
        fixed += k.mh;
        cross = Math.max(cross, k.mw);
    }
    var gaps = gap * Math.max(0, kids.length - 1);
    var weighted = 0;
    if (weights > 0) {
        var remaining = isFinite(innerH) ? Math.max(0, innerH - fixed - gaps) : 0;
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            if (!(k.spec && k.spec.weight > 0)) continue;
            if (isFinite(innerH)) measure(k, innerW, remaining * k.spec.weight / weights, false, true);
            else measure(k, innerW, Infinity, false, false);
            weighted += k.mh;
            cross = Math.max(cross, k.mw);
        }
    }
    var main = weights > 0 && isFinite(innerH) ? innerH : fixed + weighted + gaps;
    return [cross, main];
}

function row(n, s, innerW, innerH) {
    var kids = n.kids || [];
    var gap = s.gap;
    var used = 0, cross = 0, weights = 0, fixed = 0;
    var i, k;
    for (i = 0; i < kids.length; i++) {
        k = kids[i];
        if (k.spec && k.spec.weight > 0) { weights += k.spec.weight; continue; }
        var left = isFinite(innerW) ? Math.max(0, innerW - used) : Infinity;
        measure(k, left, innerH, false, false);
        used += k.mw + gap;
        fixed += k.mw;
        cross = Math.max(cross, k.mh);
    }
    var gaps = gap * Math.max(0, kids.length - 1);
    var weighted = 0;
    if (weights > 0) {
        var remaining = isFinite(innerW) ? Math.max(0, innerW - fixed - gaps) : 0;
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            if (!(k.spec && k.spec.weight > 0)) continue;
            measure(k, remaining * k.spec.weight / weights, innerH, true, false);
            weighted += k.mw;
            cross = Math.max(cross, k.mh);
        }
    }
    var main = weights > 0 && isFinite(innerW) ? innerW : fixed + weighted + gaps;
    return [main, cross];
}

// A Row that wraps: children keep their own widths, onto new lines when
// the line is full.
function flow(n, s, innerW, innerH) {
    var kids = n.kids || [];
    var gap = s.gap;
    var lines = [];
    var line = { items: [], w: 0, h: 0 };
    for (var i = 0; i < kids.length; i++) {
        var k = kids[i];
        measure(k, innerW, innerH, false, false);
        if (line.items.length && line.w + gap + k.mw > innerW + 0.5) {
            lines.push(line);
            line = { items: [], w: 0, h: 0 };
        }
        line.w += (line.items.length ? gap : 0) + k.mw;
        line.h = Math.max(line.h, k.mh);
        line.items.push(k);
    }
    if (line.items.length) lines.push(line);
    n.flowLines = lines;
    var w = 0, h = 0;
    for (var j = 0; j < lines.length; j++) {
        w = Math.max(w, lines[j].w);
        h += lines[j].h + (j ? gap : 0);
    }
    return [w, h];
}

function box(n, innerW, innerH) {
    var kids = n.kids || [];
    var w = 0, h = 0;
    for (var i = 0; i < kids.length; i++) {
        measure(kids[i], innerW, innerH, false, false);
        w = Math.max(w, kids[i].mw);
        h = Math.max(h, kids[i].mh);
    }
    return [w, h];
}

// Fixed columns: each child gets a cell's width, rows as tall as their
// tallest; the grid takes the whole width it's offered.
function grid(n, s, innerW) {
    var kids = n.kids || [];
    var cols = s.columns, gap = s.gap;
    var cell = isFinite(innerW) ? Math.max(0, (innerW - gap * (cols - 1)) / cols) : 120;
    var heights = [];
    for (var i = 0; i < kids.length; i++) {
        measure(kids[i], cell, Infinity, false, false);
        var r = Math.floor(i / cols);
        heights[r] = Math.max(heights[r] || 0, kids[i].mh);
    }
    n.gridCell = cell;
    n.gridHeights = heights;
    var h = 0;
    for (var j = 0; j < heights.length; j++) h += heights[j] + (j ? gap : 0);
    return [isFinite(innerW) ? innerW : cols * cell + gap * (cols - 1), h];
}

// ---- placing ----

// Where `count` items of total `sum` start, and the step between them, in
// `space` (Compose's Arrangement).
function arrange(justify, space, sum, count, gap) {
    var free = space - sum;
    switch (justify) {
    case "center": return { start: (free - gap * Math.max(0, count - 1)) / 2, gap: gap };
    case "end": return { start: free - gap * Math.max(0, count - 1), gap: gap };
    case "spaceBetween": return count > 1 ? { start: 0, gap: Math.max(0, free) / (count - 1) } : { start: 0, gap: 0 };
    case "spaceAround": return { start: Math.max(0, free) / count / 2, gap: Math.max(0, free) / count };
    case "spaceEvenly": return { start: Math.max(0, free) / (count + 1), gap: Math.max(0, free) / (count + 1) };
    }
    return { start: 0, gap: gap };
}

function crossOffset(align, space, size, startWords, endWords) {
    if (startWords.indexOf(align) >= 0) return 0;
    if (endWords.indexOf(align) >= 0) return space - size;
    return (space - size) / 2;
}

function put(k, x, y) {
    var o = k.spec && k.spec.offset;
    k.x = x + (o ? o[0] || 0 : 0);
    k.y = y + (o ? o[1] || 0 : 0);
    place(k);
}

// Positions n's children inside it (n's own size is final by now).
function place(n) {
    var s = n.spec;
    if (!s) return;
    var kids = n.kids || [];
    var pad = s.pad;
    var W = Math.max(0, n.mw - pad[0] - pad[2]);
    var H = Math.max(0, n.mh - pad[1] - pad[3]);
    var i, k, a, pos;
    if (s.kind === "Column" && s.reverse) {
        // Listed from the end: the first child at the bottom, the rest
        // above it, at the bottom while they don't fill it.
        var total = 0;
        for (i = 0; i < kids.length; i++) total += kids[i].mh + (i ? s.gap : 0);
        pos = Math.max(H, total);
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            pos -= k.mh;
            var rx = s.align === "center" ? (W - k.mw) / 2 : s.align === "end" ? W - k.mw : 0;
            put(k, pad[0] + rx, pad[1] + pos);
            pos -= s.gap;
        }
    } else if (s.kind === "Column" || s.kind === "Popup") {
        var sum = 0;
        for (i = 0; i < kids.length; i++) sum += kids[i].mh;
        a = arrange(s.scroll ? "" : s.justify, s.scroll ? Math.max(H, n.contentHeight) : H, sum, kids.length, s.gap);
        pos = a.start;
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            var x = s.align === "center" ? (W - k.mw) / 2 : s.align === "end" ? W - k.mw : 0;
            put(k, pad[0] + x, pad[1] + pos);
            pos += k.mh + a.gap;
        }
    } else if (s.kind === "Row" && !s.wrap) {
        var total = 0;
        for (i = 0; i < kids.length; i++) total += kids[i].mw;
        a = arrange(s.justify, W, total, kids.length, s.gap);
        pos = a.start;
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            put(k, pad[0] + pos, pad[1] + crossOffset(s.align, H, k.mh, ["top", "start"], ["bottom", "end"]));
            pos += k.mw + a.gap;
        }
    } else if (s.kind === "Row" || s.kind === "Flow") {
        var lines = n.flowLines || [];
        var y = 0;
        for (var j = 0; j < lines.length; j++) {
            var line = lines[j];
            var width = 0;
            for (i = 0; i < line.items.length; i++) width += line.items[i].mw;
            a = arrange(s.justify, W, width, line.items.length, s.gap);
            pos = a.start;
            for (i = 0; i < line.items.length; i++) {
                k = line.items[i];
                put(k, pad[0] + pos, pad[1] + y + crossOffset(s.align, line.h, k.mh, ["top", "start"], ["bottom", "end"]));
                pos += k.mw + a.gap;
            }
            y += line.h + s.gap;
        }
    } else if (s.kind === "Box") {
        for (i = 0; i < kids.length; i++) {
            k = kids[i];
            var al = s.align;
            var bx = al === "center" || al === "top" || al === "bottom" ? (W - k.mw) / 2
                   : al === "end" || al === "topEnd" || al === "bottomEnd" ? W - k.mw : 0;
            var by = al === "center" || al === "start" || al === "end" ? (H - k.mh) / 2
                   : al === "bottom" || al === "bottomStart" || al === "bottomEnd" ? H - k.mh : 0;
            put(k, pad[0] + bx, pad[1] + by);
        }
    } else if (s.kind === "Grid") {
        var cell = n.gridCell || 0;
        var heights = n.gridHeights || [];
        var top = 0;
        // Listed from the end: the first row at the bottom.
        var rowsH = 0;
        for (var hr = 0; hr < heights.length; hr++) rowsH += heights[hr] + (hr ? s.gap : 0);
        var bottom = Math.max(H, rowsH);
        for (i = 0; i < kids.length; i++) {
            var r = Math.floor(i / s.columns), c = i % s.columns;
            if (c === 0 && r > 0) top += heights[r - 1] + s.gap;
            put(kids[i], pad[0] + c * (cell + s.gap), pad[1] + (s.reverse ? bottom - top - heights[r] : top));
        }
    }
    if (n.laidOut) n.laidOut();
}

// The whole tree in a w x h area.
function layout(root, w, h) {
    measure(root, w, h, true, true);
    root.x = 0;
    root.y = 0;
    place(root);
}

// A Popup's menu: as big as its content, up to the area it shows in.
function layoutPopup(popup, maxW, maxH) {
    measure(popup, maxW, maxH, false, false);
    place(popup);
}
