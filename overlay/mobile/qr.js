.pragma library
// QR codes for the share sheet: text (UTF-8, byte mode) to a square of
// modules, versions 1 to 40, the error correction as high as still fits
// in the smallest version that holds it at the level asked (M by default,
// L for long links, as omalauncher's widget links need). It follows
// ISO/IEC 18004 as Project Nayuki's QR Code generator lays it out (MIT):
// the same tables, Reed-Solomon over GF(256) with 0x11D, interleaved
// blocks, function patterns, the eight masks scored by the standard's
// penalty rules. encode(text) -> { size, dark(x, y) } or null when too long.

var ECC_CODEWORDS_PER_BLOCK = [
    // L
    [-1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30],
    // M
    [-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28],
    // Q
    [-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30],
    // H
    [-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30]
];
var NUM_ERROR_CORRECTION_BLOCKS = [
    [-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25],
    [-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49],
    [-1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68],
    [-1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81]
];
// The format bits of each level (L, M, Q, H).
var FORMAT_BITS = [1, 0, 3, 2];

function utf8(text) {
    var s = String(text), out = [];
    for (var i = 0; i < s.length; i++) {
        var c = s.charCodeAt(i);
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < s.length) {
            var low = s.charCodeAt(i + 1);
            if (low >= 0xdc00 && low < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00); i++; }
        }
        if (c < 0x80) out.push(c);
        else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
        else if (c < 0x10000) out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
        else out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    }
    return out;
}

function numRawDataModules(ver) {
    var result = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        var numAlign = Math.floor(ver / 7) + 2;
        result -= (25 * numAlign - 10) * numAlign - 55;
        if (ver >= 7) result -= 36;
    }
    return result;
}

function numDataCodewords(ver, ecl) {
    return Math.floor(numRawDataModules(ver) / 8) - ECC_CODEWORDS_PER_BLOCK[ecl][ver] * NUM_ERROR_CORRECTION_BLOCKS[ecl][ver];
}

function gfMultiply(x, y) {
    var z = 0;
    for (var i = 7; i >= 0; i--) {
        z = (z << 1) ^ ((z >>> 7) * 0x11d);
        z ^= ((y >>> i) & 1) * x;
    }
    return z & 0xff;
}

function rsDivisor(degree) {
    var result = [];
    for (var i = 0; i < degree - 1; i++) result.push(0);
    result.push(1);
    var root = 1;
    for (var k = 0; k < degree; k++) {
        for (var j = 0; j < result.length; j++) {
            result[j] = gfMultiply(result[j], root);
            if (j + 1 < result.length) result[j] ^= result[j + 1];
        }
        root = gfMultiply(root, 0x02);
    }
    return result;
}

function rsRemainder(data, divisor) {
    var result = divisor.map(function () { return 0; });
    for (var i = 0; i < data.length; i++) {
        var factor = data[i] ^ result.shift();
        result.push(0);
        for (var j = 0; j < divisor.length; j++) result[j] ^= gfMultiply(divisor[j], factor);
    }
    return result;
}

function getBit(x, i) {
    return ((x >>> i) & 1) !== 0;
}

function Code(ver, ecl, dataCodewords) {
    this.ver = ver;
    this.size = ver * 4 + 17;
    this.ecl = ecl;
    this.modules = [];
    this.isFunction = [];
    for (var y = 0; y < this.size; y++) {
        var row = [], fn = [];
        for (var x = 0; x < this.size; x++) { row.push(false); fn.push(false); }
        this.modules.push(row);
        this.isFunction.push(fn);
    }
    this.drawFunctionPatterns();
    var all = this.addEccAndInterleave(dataCodewords);
    this.drawCodewords(all);
    var best = 0, bestPenalty = Infinity;
    for (var m = 0; m < 8; m++) {
        this.applyMask(m);
        this.drawFormatBits(m);
        var penalty = this.penalty();
        if (penalty < bestPenalty) { best = m; bestPenalty = penalty; }
        this.applyMask(m);
    }
    this.mask = best;
    this.applyMask(best);
    this.drawFormatBits(best);
}

Code.prototype.set = function (x, y, dark) {
    this.modules[y][x] = dark;
    this.isFunction[y][x] = true;
};

Code.prototype.drawFunctionPatterns = function () {
    var size = this.size;
    for (var i = 0; i < size; i++) {
        this.set(6, i, i % 2 === 0);
        this.set(i, 6, i % 2 === 0);
    }
    this.drawFinder(3, 3);
    this.drawFinder(size - 4, 3);
    this.drawFinder(3, size - 4);
    var pos = this.alignmentPositions();
    var n = pos.length;
    for (var a = 0; a < n; a++) {
        for (var b = 0; b < n; b++) {
            if ((a === 0 && b === 0) || (a === 0 && b === n - 1) || (a === n - 1 && b === 0)) continue;
            this.drawAlignment(pos[a], pos[b]);
        }
    }
    this.drawFormatBits(0);
    this.drawVersion();
};

Code.prototype.drawFinder = function (x, y) {
    for (var dy = -4; dy <= 4; dy++) {
        for (var dx = -4; dx <= 4; dx++) {
            var dist = Math.max(Math.abs(dx), Math.abs(dy));
            var xx = x + dx, yy = y + dy;
            if (xx >= 0 && xx < this.size && yy >= 0 && yy < this.size) this.set(xx, yy, dist !== 2 && dist !== 4);
        }
    }
};

Code.prototype.drawAlignment = function (x, y) {
    for (var dy = -2; dy <= 2; dy++)
        for (var dx = -2; dx <= 2; dx++) this.set(x + dx, y + dy, Math.max(Math.abs(dx), Math.abs(dy)) !== 1);
};

Code.prototype.alignmentPositions = function () {
    if (this.ver === 1) return [];
    var numAlign = Math.floor(this.ver / 7) + 2;
    var step = this.ver === 32 ? 26 : Math.ceil((this.ver * 4 + 4) / (numAlign * 2 - 2)) * 2;
    var result = [6];
    for (var pos = this.size - 7; result.length < numAlign; pos -= step) result.splice(1, 0, pos);
    return result;
};

Code.prototype.drawFormatBits = function (mask) {
    var data = (FORMAT_BITS[this.ecl] << 3) | mask;
    var rem = data;
    for (var i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
    var bits = ((data << 10) | rem) ^ 0x5412;
    var size = this.size;
    for (var a = 0; a <= 5; a++) this.set(8, a, getBit(bits, a));
    this.set(8, 7, getBit(bits, 6));
    this.set(8, 8, getBit(bits, 7));
    this.set(7, 8, getBit(bits, 8));
    for (var b = 9; b < 15; b++) this.set(14 - b, 8, getBit(bits, b));
    for (var c = 0; c < 8; c++) this.set(size - 1 - c, 8, getBit(bits, c));
    for (var d = 8; d < 15; d++) this.set(8, size - 15 + d, getBit(bits, d));
    this.set(8, size - 8, true);
};

Code.prototype.drawVersion = function () {
    if (this.ver < 7) return;
    var rem = this.ver;
    for (var i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >>> 11) * 0x1f25);
    var bits = (this.ver << 12) | rem;
    for (var k = 0; k < 18; k++) {
        var dark = getBit(bits, k);
        var a = this.size - 11 + (k % 3), b = Math.floor(k / 3);
        this.set(a, b, dark);
        this.set(b, a, dark);
    }
};

Code.prototype.addEccAndInterleave = function (data) {
    var ver = this.ver, ecl = this.ecl;
    var numBlocks = NUM_ERROR_CORRECTION_BLOCKS[ecl][ver];
    var blockEccLen = ECC_CODEWORDS_PER_BLOCK[ecl][ver];
    var rawCodewords = Math.floor(numRawDataModules(ver) / 8);
    var numShortBlocks = numBlocks - rawCodewords % numBlocks;
    var shortBlockLen = Math.floor(rawCodewords / numBlocks);
    var blocks = [];
    var divisor = rsDivisor(blockEccLen);
    for (var i = 0, k = 0; i < numBlocks; i++) {
        var dat = data.slice(k, k + shortBlockLen - blockEccLen + (i < numShortBlocks ? 0 : 1));
        k += dat.length;
        var ecc = rsRemainder(dat, divisor);
        if (i < numShortBlocks) dat.push(0);
        blocks.push(dat.concat(ecc));
    }
    var result = [];
    for (var j = 0; j < blocks[0].length; j++) {
        for (var b = 0; b < blocks.length; b++) {
            if (j !== shortBlockLen - blockEccLen || b >= numShortBlocks) result.push(blocks[b][j]);
        }
    }
    return result;
};

Code.prototype.drawCodewords = function (data) {
    var size = this.size;
    var i = 0;
    for (var right = size - 1; right >= 1; right -= 2) {
        if (right === 6) right = 5;
        for (var vert = 0; vert < size; vert++) {
            for (var j = 0; j < 2; j++) {
                var x = right - j;
                var upward = ((right + 1) & 2) === 0;
                var y = upward ? size - 1 - vert : vert;
                if (!this.isFunction[y][x] && i < data.length * 8) {
                    this.modules[y][x] = getBit(data[i >>> 3], 7 - (i & 7));
                    i++;
                }
            }
        }
    }
};

Code.prototype.applyMask = function (mask) {
    for (var y = 0; y < this.size; y++) {
        for (var x = 0; x < this.size; x++) {
            var invert;
            switch (mask) {
            case 0: invert = (x + y) % 2 === 0; break;
            case 1: invert = y % 2 === 0; break;
            case 2: invert = x % 3 === 0; break;
            case 3: invert = (x + y) % 3 === 0; break;
            case 4: invert = (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0; break;
            case 5: invert = x * y % 2 + x * y % 3 === 0; break;
            case 6: invert = (x * y % 2 + x * y % 3) % 2 === 0; break;
            default: invert = ((x + y) % 2 + x * y % 3) % 2 === 0; break;
            }
            if (!this.isFunction[y][x] && invert) this.modules[y][x] = !this.modules[y][x];
        }
    }
};

// The standard's penalty: long runs, 2x2 blocks, finder-like patterns, and
// the dark modules' share away from half.
Code.prototype.penalty = function () {
    var size = this.size, m = this.modules;
    var result = 0, x, y;
    function runs(get) {
        var score = 0;
        for (var a = 0; a < size; a++) {
            var color = get(a, 0), run = 1;
            for (var b = 1; b < size; b++) {
                var c = get(a, b);
                if (c === color) {
                    run++;
                    if (run === 5) score += 3;
                    else if (run > 5) score += 1;
                } else {
                    color = c;
                    run = 1;
                }
            }
        }
        return score;
    }
    result += runs(function (a, b) { return m[a][b]; });
    result += runs(function (a, b) { return m[b][a]; });
    for (y = 0; y < size - 1; y++)
        for (x = 0; x < size - 1; x++) {
            var c0 = m[y][x];
            if (c0 === m[y][x + 1] && c0 === m[y + 1][x] && c0 === m[y + 1][x + 1]) result += 3;
        }
    // 1:1:3:1:1 with four light modules on one side.
    var patterns = ["10111010000", "00001011101"];
    function finderLike(get) {
        var score = 0;
        for (var a = 0; a < size; a++) {
            var line = "";
            for (var b = 0; b < size; b++) line += get(a, b) ? "1" : "0";
            for (var p = 0; p < patterns.length; p++) {
                for (var at = line.indexOf(patterns[p]); at >= 0; at = line.indexOf(patterns[p], at + 1)) score += 40;
            }
        }
        return score;
    }
    result += finderLike(function (a, b) { return m[a][b]; });
    result += finderLike(function (a, b) { return m[b][a]; });
    var dark = 0;
    for (y = 0; y < size; y++) for (x = 0; x < size; x++) if (m[y][x]) dark++;
    var total = size * size;
    var k = Math.ceil(Math.abs(dark * 20 - total * 10) / total) - 1;
    result += Math.max(0, k) * 10;
    return result;
};

// The smallest version that holds text at ecl (0 L, 1 M, 2 Q, 3 H), with
// the error correction raised while it still fits; null when nothing does.
function encode(text, ecl) {
    var bytes = utf8(text);
    var want = ecl === undefined ? 1 : ecl;
    var ver, used = 0;
    for (ver = 1; ver <= 40; ver++) {
        var countBits = ver <= 9 ? 8 : 16;
        used = 4 + countBits + bytes.length * 8;
        if (bytes.length < (1 << countBits) && used <= numDataCodewords(ver, want) * 8) break;
    }
    if (ver > 40) return null;
    for (var better = want + 1; better <= 3; better++)
        if (used <= numDataCodewords(ver, better) * 8) want = better;
    var capacity = numDataCodewords(ver, want) * 8;
    var bits = [];
    function put(value, n) { for (var i = n - 1; i >= 0; i--) bits.push((value >>> i) & 1); }
    put(4, 4);
    put(bytes.length, ver <= 9 ? 8 : 16);
    for (var i = 0; i < bytes.length; i++) put(bytes[i], 8);
    put(0, Math.min(4, capacity - bits.length));
    put(0, (8 - bits.length % 8) % 8);
    for (var pad = 0xec; bits.length < capacity; pad ^= 0xec ^ 0x11) put(pad, 8);
    var codewords = [];
    for (var b = 0; b < bits.length; b += 8) {
        var v = 0;
        for (var j = 0; j < 8; j++) v = (v << 1) | bits[b + j];
        codewords.push(v);
    }
    var code = new Code(ver, want, codewords);
    return {
        version: ver,
        size: code.size,
        ecl: want,
        mask: code.mask,
        dark: function (x, y) { return x >= 0 && y >= 0 && x < code.size && y < code.size && code.modules[y][x]; }
    };
}
