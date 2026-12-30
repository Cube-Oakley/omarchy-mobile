/*
 * OWL, the widget language of omalauncher, as one JavaScript ES module for Omarchy Mobile:
 * the lexer, parser, compiler, built-in functions and a runtime instance that a renderer drives.
 * It runs in Node.js and in Qt 6 QML (import "owl.mjs" as Owl), so it keeps to what Qt's V4
 * engine has: no Intl, no object spread, no class fields, no Unicode regex classes, no trimEnd.
 *
 * Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).
 * See LICENSE-omalauncher next to this file. Source of truth: owl/src/main/kotlin/dev/omalauncher/widgets/lang
 * (Lexer, Parser, Ast, Compiler, Builtins, Program, Schema, ShellWords, Value, Json, PersistedValues, Sprite)
 * and the runtime semantics of app/.../widgets/runtime/WidgetInstance.kt and widgets/render.
 */

// ---------------------------------------------------------------------------------------------
// Characters, as Kotlin sees them
// ---------------------------------------------------------------------------------------------

/** Kotlin's Char.isWhitespace(): Unicode spaces (Zs, Zl, Zp), \t \n \u000B \f \r and \u001C-\u001F. */
function isWsCode(c) {
  if (c <= 32) return c === 32 || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f);
  if (c < 0xa0) return false;
  return c === 0xa0 || c === 0x1680 || (c >= 0x2000 && c <= 0x200a) || c === 0x2028 || c === 0x2029 ||
    c === 0x202f || c === 0x205f || c === 0x3000;
}

function isWs(ch) {
  return ch !== undefined && ch.length > 0 && isWsCode(ch.charCodeAt(0));
}

function ktTrim(s) {
  var a = 0;
  var b = s.length;
  while (a < b && isWsCode(s.charCodeAt(a))) a++;
  while (b > a && isWsCode(s.charCodeAt(b - 1))) b--;
  return a === 0 && b === s.length ? s : s.substring(a, b);
}

function ktTrimEnd(s) {
  var b = s.length;
  while (b > 0 && isWsCode(s.charCodeAt(b - 1))) b--;
  return b === s.length ? s : s.substring(0, b);
}

function isBlank(s) {
  for (var i = 0; i < s.length; i++) if (!isWsCode(s.charCodeAt(i))) return false;
  return true;
}

/** Kotlin's String.lines(): split at \r\n, \n and \r. */
function ktLines(s) {
  return s.split(/\r\n|\n|\r/);
}

function startsWith(s, p, at) {
  return s.substr(at || 0, p.length) === p;
}

function endsWith(s, p) {
  return p.length <= s.length && s.substring(s.length - p.length) === p;
}

/** Every occurrence of [a] in [s] replaced by [b], as Kotlin's String.replace(String, String). */
function replaceAllText(s, a, b) {
  if (a === "") {
    var out = b;
    for (var i = 0; i < s.length; i++) out += s.charAt(i) + b;
    return out;
  }
  return s.split(a).join(b);
}

/** Unicode classes where the engine has them (Node), else close approximations (QML's V4 has no \p{}). */
var UNI = (function () {
  try {
    return {
      L: new RegExp("^\\p{L}$", "u"),
      Nd: new RegExp("^\\p{Nd}$", "u"),
      Lu: new RegExp("^\\p{Lu}$", "u"),
    };
  } catch (e) {
    return null;
  }
})();

var UNCASED_LETTERS = [
  0x00aa, 0x00aa, 0x00ba, 0x00ba, 0x01bb, 0x01bb, 0x01c0, 0x01c3, 0x0294, 0x0294, 0x02b0, 0x02c1, 0x02c6, 0x02d1,
  0x05d0, 0x05ea, 0x05ef, 0x05f2, 0x0620, 0x064a, 0x066e, 0x066f, 0x0671, 0x06d3, 0x06d5, 0x06d5, 0x06e5, 0x06e6,
  0x06ee, 0x06ef, 0x06fa, 0x06fc, 0x06ff, 0x06ff, 0x0904, 0x0939, 0x093d, 0x093d, 0x0950, 0x0950, 0x0958, 0x0961,
  0x0985, 0x09b9, 0x0e01, 0x0e30, 0x0e32, 0x0e33, 0x0e40, 0x0e46, 0x10d0, 0x10fa, 0x1100, 0x11ff, 0x3005, 0x3006,
  0x3041, 0x3096, 0x309d, 0x309f, 0x30a1, 0x30fa, 0x30fc, 0x30ff, 0x3105, 0x312f, 0x3131, 0x318e, 0x3400, 0x4dbf,
  0x4e00, 0x9fff, 0xa000, 0xa48c, 0xac00, 0xd7a3, 0xf900, 0xfaff, 0xff66, 0xff9f,
];
var DIGIT_RANGES = [
  0x0660, 0x0669, 0x06f0, 0x06f9, 0x07c0, 0x07c9, 0x0966, 0x096f, 0x09e6, 0x09ef, 0x0a66, 0x0a6f, 0x0ae6, 0x0aef,
  0x0b66, 0x0b6f, 0x0be6, 0x0bef, 0x0c66, 0x0c6f, 0x0ce6, 0x0cef, 0x0d66, 0x0d6f, 0x0de6, 0x0def, 0x0e50, 0x0e59,
  0x0ed0, 0x0ed9, 0x0f20, 0x0f29, 0x1040, 0x1049, 0x1090, 0x1099, 0x17e0, 0x17e9, 0x1810, 0x1819, 0xff10, 0xff19,
];

function inRanges(c, r) {
  for (var i = 0; i < r.length; i += 2) if (c >= r[i] && c <= r[i + 1]) return true;
  return false;
}

/** Character.isLetter for one UTF-16 unit. */
function isLetter(ch) {
  if (ch === undefined || ch === "") return false;
  var c = ch.charCodeAt(0);
  if (c < 128) return (c >= 65 && c <= 90) || (c >= 97 && c <= 122);
  if (c >= 0xd800 && c <= 0xdfff) return false;
  if (UNI) return UNI.L.test(ch);
  return ch.toLowerCase() !== ch.toUpperCase() || inRanges(c, UNCASED_LETTERS);
}

/** Character.isDigit: any script's decimal digits. */
function isDigit(ch) {
  if (ch === undefined || ch === "") return false;
  var c = ch.charCodeAt(0);
  if (c < 128) return c >= 48 && c <= 57;
  if (UNI) return UNI.Nd.test(ch);
  return inRanges(c, DIGIT_RANGES);
}

function isLetterOrDigit(ch) {
  return isLetter(ch) || isDigit(ch);
}

function isAsciiDigit(ch) {
  return ch !== undefined && ch.length === 1 && ch >= "0" && ch <= "9";
}

function isUpper(ch) {
  if (ch === undefined || ch === "") return false;
  var c = ch.charCodeAt(0);
  if (c < 128) return c >= 65 && c <= 90;
  if (UNI) return UNI.Lu.test(ch);
  return ch === ch.toUpperCase() && ch !== ch.toLowerCase();
}

// ---------------------------------------------------------------------------------------------
// Numbers, as Kotlin converts them
// ---------------------------------------------------------------------------------------------

/** Kotlin's String.toDoubleOrNull() (Java's Double.valueOf grammar): null when it isn't a number. */
var JAVA_FLOAT =
  /^[\x00-\x20]*([+-]?)(NaN|Infinity|((\d+\.?\d*|\.\d+)([eE][+-]?\d+)?|0[xX]([0-9a-fA-F]+\.?|[0-9a-fA-F]*\.[0-9a-fA-F]+)[pP]([+-]?\d+))[fFdD]?)[\x00-\x20]*$/;

function toDoubleOrNull(s) {
  var m = JAVA_FLOAT.exec(s);
  if (!m) return null;
  var sign = m[1] === "-" ? -1 : 1;
  if (m[2] === "NaN") return NaN;
  if (m[2] === "Infinity") return sign * Infinity;
  if (m[6] !== undefined) {
    var hex = m[6];
    var dot = hex.indexOf(".");
    var whole = dot < 0 ? hex : hex.substring(0, dot);
    var frac = dot < 0 ? "" : hex.substring(dot + 1);
    var v = 0;
    for (var i = 0; i < whole.length; i++) v = v * 16 + parseInt(whole.charAt(i), 16);
    var scale = 1 / 16;
    for (var j = 0; j < frac.length; j++) {
      v += parseInt(frac.charAt(j), 16) * scale;
      scale /= 16;
    }
    return sign * v * Math.pow(2, parseInt(m[7], 10));
  }
  return sign * parseFloat(m[3]);
}

/** Kotlin's String.toIntOrNull() in base 10. */
function toIntOrNull(s) {
  if (!/^[+-]?\d+$/.test(s)) return null;
  var v = parseInt(s, 10);
  if (v > 2147483647 || v < -2147483648) return null;
  return v + 0;
}

var LONG_MAX = 9223372036854775807;
var LONG_MIN = -9223372036854775808;

/** Double.toLong(): toward zero, NaN as 0, clamped to Long's range. */
function toLong(d) {
  if (d !== d) return 0;
  if (d >= LONG_MAX) return LONG_MAX;
  if (d <= LONG_MIN) return LONG_MIN;
  return Math.trunc(d) + 0;
}

/** Double.toInt(): toward zero, NaN as 0, clamped to Int's range. */
function toInt(d) {
  if (d !== d) return 0;
  if (d >= 2147483647) return 2147483647;
  if (d <= -2147483648) return -2147483648;
  return Math.trunc(d) + 0;
}

/** Java's Double.compare: a total order, -0.0 before 0.0 and NaN after everything. */
function dcompare(x, y) {
  if (x < y) return -1;
  if (x > y) return 1;
  var xn = x !== x;
  var yn = y !== y;
  if (xn || yn) return xn && yn ? 0 : xn ? 1 : -1;
  if (x === 0 && y === 0) {
    var a = 1 / x < 0;
    var b = 1 / y < 0;
    return a === b ? 0 : a ? -1 : 1;
  }
  return 0;
}

function coerceIn(x, lo, hi) {
  if (lo > hi) throw new Error("Cannot coerce value to an empty range: maximum " + hi + " is less than minimum " + lo + ".");
  if (x < lo) return lo;
  if (x > hi) return hi;
  return x;
}

/** Strings compare by UTF-16 units, like Java's String.compareTo. */
function strcmp(a, b) {
  return a < b ? -1 : a > b ? 1 : 0;
}

/** A stable sort (Kotlin's sortedWith is; QML's Array.prototype.sort isn't). */
function stableSort(items, cmp) {
  var a = items.slice();
  var n = a.length;
  if (n < 2) return a;
  var b = new Array(n);
  for (var width = 1; width < n; width *= 2) {
    for (var lo = 0; lo < n; lo += 2 * width) {
      var mid = Math.min(lo + width, n);
      var hi = Math.min(lo + 2 * width, n);
      var i = lo;
      var j = mid;
      var k = lo;
      while (i < mid && j < hi) b[k++] = cmp(a[j], a[i]) < 0 ? a[j++] : a[i++];
      while (i < mid) b[k++] = a[i++];
      while (j < hi) b[k++] = a[j++];
    }
    var t = a;
    a = b;
    b = t;
  }
  return a;
}

/** The shortest decimal digits of |x| and its exponent: 1.005 is ["1005", 0]. */
function decimalDigits(x) {
  var e = Math.abs(x).toExponential();
  var at = e.indexOf("e");
  return [e.substring(0, at).replace(".", ""), parseInt(e.substring(at + 1), 10)];
}

/**
 * Java's String.format(Locale.ROOT, "%.{digits}f", x): half-up rounding of the shortest decimal form
 * (so 2.675 is "2.68", where JavaScript's toFixed gives "2.67"), and "-0.0" for a negative zero.
 */
function javaFixed(x, digits) {
  if (x !== x) return "NaN";
  if (x === Infinity) return "Infinity";
  if (x === -Infinity) return "-Infinity";
  var neg = x < 0 || (x === 0 && 1 / x < 0);
  var dd = decimalDigits(x);
  var ds = dd[0];
  var exp = dd[1];
  if (x === 0) {
    ds = "0";
    exp = 0;
  }
  // Digits as an array, with the point after (exp + 1) of them.
  var point = exp + 1;
  var arr = [];
  var i;
  if (point <= 0) {
    for (i = 0; i < 1 - point; i++) arr.push(0);
    point = 1;
  }
  for (i = 0; i < ds.length; i++) arr.push(ds.charCodeAt(i) - 48);
  while (arr.length < point + digits + 1) arr.push(0);
  var keep = point + digits;
  var up = arr[keep] >= 5;
  arr.length = keep;
  if (up) {
    var k = keep - 1;
    while (k >= 0) {
      if (arr[k] === 9) {
        arr[k] = 0;
        k--;
      } else {
        arr[k]++;
        break;
      }
    }
    if (k < 0) {
      arr.unshift(1);
      point++;
    }
  }
  var intPart = arr.slice(0, point).join("").replace(/^0+(?=\d)/, "");
  if (intPart === "") intPart = "0";
  var frac = arr.slice(point).join("");
  return (neg ? "-" : "") + intPart + (digits > 0 ? "." + frac : "");
}

// ---------------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------------

/** A compile error at a source offset. */
function CompileError(message, pos) {
  this.name = "CompileError";
  this.message = message;
  this.pos = pos;
}
CompileError.prototype = Object.create(Error.prototype);
CompileError.prototype.constructor = CompileError;

/** A widget's own error at run time: reported, never thrown into the renderer. */
function WidgetError(message) {
  this.name = "WidgetError";
  this.message = message;
}
WidgetError.prototype = Object.create(Error.prototype);
WidgetError.prototype.constructor = WidgetError;

function lineCol(text, pos) {
  var line = 1;
  var col = 1;
  var n = Math.min(pos, text.length);
  for (var i = 0; i < n; i++) {
    if (text.charCodeAt(i) === 10) {
      line++;
      col = 1;
    } else {
      col++;
    }
  }
  return [line, col];
}

/** "line:col: message", the offending line and a caret, as omalauncher's Source.format. */
function formatError(text, message, pos) {
  var lc = lineCol(text, pos);
  var src = ktLines(text)[lc[0] - 1];
  if (src === undefined) src = "";
  var pad = "";
  for (var i = 0; i < lc[1] - 1; i++) pad += " ";
  return lc[0] + ":" + lc[1] + ": " + message + "\n  " + ktTrimEnd(src) + "\n  " + pad + "^";
}

function errorMessage(e) {
  if (e && typeof e.message === "string") return e.message;
  return String(e);
}

// ---------------------------------------------------------------------------------------------
// Values
//
// null, numbers, strings and booleans are themselves; lists are arrays; maps are OMap (insertion
// ordered, like Kotlin's LinkedHashMap, which a plain object isn't for keys like "10"); colors are Col,
// gradients Gradient and arrow functions Fn. Values never change once made.
// ---------------------------------------------------------------------------------------------

function OMap(m) {
  this.m = m || new Map();
}

OMap.prototype.get = function (k) {
  var v = this.m.get(k);
  return v === undefined ? null : v;
};

OMap.prototype.has = function (k) {
  return this.m.has(k);
};

function omap(pairs) {
  var m = new Map();
  for (var i = 0; i < pairs.length; i += 2) m.set(pairs[i], pairs[i + 1]);
  return new OMap(m);
}

/** A color: a theme name (resolved when drawn, so it follows theme changes) or a fixed ARGB, times alpha. */
function Col(theme, argb, alpha) {
  this.theme = theme;
  this.argb = argb | 0;
  this.alpha = alpha === undefined ? 1 : alpha;
}

/** linear from (x0, y0) to (x1, y1), or radial around (x0, y0) with radius x1. */
function Gradient(radial, coords, colors) {
  this.radial = radial;
  this.coords = coords;
  this.colors = colors;
}

/** An arrow function, only ever passed to built-ins like map and filter. */
function Fn(arity, call) {
  this.arity = arity;
  this.call = call;
}

var GRAY = 0xff888888 | 0;

function isObj(v) {
  return v instanceof OMap;
}

function truthy(v) {
  if (v === null || v === undefined) return false;
  switch (typeof v) {
    case "boolean":
      return v;
    case "number":
      return v !== 0 && v === v;
    case "string":
      return v.length > 0;
  }
  if (Array.isArray(v)) return v.length > 0;
  if (v instanceof OMap) return v.m.size > 0;
  return true;
}

function removeSuffix(s, suffix) {
  return endsWith(s, suffix) ? s.substring(0, s.length - suffix.length) : s;
}

/** Value.num(): numbers from numbers, numeric text ("42%" too) and booleans; null for anything else. */
function num(v) {
  if (typeof v === "number") return v;
  if (typeof v === "string") return toDoubleOrNull(ktTrim(removeSuffix(ktTrim(v), "%")));
  if (typeof v === "boolean") return v ? 1 : 0;
  return null;
}

/** Num.toString(): JavaScript's own number text matches it (integers plain, 1e21 and 1e-7 with exponents). */
function numStr(n) {
  return String(n);
}

function hex8(argb) {
  var h = (argb >>> 0).toString(16);
  while (h.length < 8) h = "0" + h;
  return h;
}

/** Java's Float.toString for a float value: the shortest digits that read back as the same float. */
function floatStr(x) {
  if (x !== x) return "NaN";
  if (x === Infinity) return "Infinity";
  if (x === -Infinity) return "-Infinity";
  if (x === Math.trunc(x) && Math.abs(x) < 1e7) return (x === 0 && 1 / x < 0 ? "-" : "") + Math.abs(x) + ".0";
  for (var p = 1; p <= 9; p++) {
    var s = x.toPrecision(p);
    if (Math.fround(parseFloat(s)) === x) return String(parseFloat(s));
  }
  return String(x);
}

/** Value.toString(). */
function toStr(v) {
  if (v === null || v === undefined) return "null";
  switch (typeof v) {
    case "string":
      return v;
    case "number":
      return numStr(v);
    case "boolean":
      return v ? "true" : "false";
  }
  if (Array.isArray(v)) {
    var parts = [];
    for (var i = 0; i < v.length; i++) parts.push(toStr(v[i]));
    return "[" + parts.join(", ") + "]";
  }
  if (v instanceof OMap) {
    var fields = [];
    v.m.forEach(function (x, k) {
      fields.push(k + ": " + toStr(x));
    });
    return "{" + fields.join(", ") + "}";
  }
  if (v instanceof Col) return v.theme !== null ? v.theme : "#" + hex8(v.argb);
  if (v instanceof Gradient) {
    return "Gradient(radial=" + v.radial + ", coords=[" + v.coords.map(floatStr).join(", ") + "], colors=[" +
      v.colors.map(function (c) {
        return "Col(theme=" + c.theme + ", argb=" + c.argb + ", alpha=" + floatStr(c.alpha) + ")";
      }).join(", ") + "])";
  }
  if (v instanceof Fn) return "<fn>";
  return String(v);
}

/**
 * Value.text(): text for display. null shows as "…", a source that hasn't produced anything yet.
 * Trailing whitespace and leading blank lines go (command output ends in a newline); leading spaces stay.
 */
function text(v) {
  if (v === null || v === undefined) return "…";
  if (typeof v === "string") {
    var s = ktTrimEnd(v);
    var a = 0;
    while (a < s.length && (s.charCodeAt(a) === 10 || s.charCodeAt(a) === 13)) a++;
    return a === 0 ? s : s.substring(a);
  }
  return toStr(v);
}

/** Structural equality, as Kotlin's data classes: numbers by Double.compare (NaN equals NaN, 0 isn't -0). */
function veq(a, b) {
  if (typeof a === "number") return typeof b === "number" && (a === b ? a !== 0 || 1 / a === 1 / b : a !== a && b !== b);
  if (a === b) return true;
  if (a === null || b === null || a === undefined || b === undefined) return false;
  if (typeof a !== "object" || typeof b !== "object") return false;
  if (Array.isArray(a)) {
    if (!Array.isArray(b) || a.length !== b.length) return false;
    for (var i = 0; i < a.length; i++) if (!veq(a[i], b[i])) return false;
    return true;
  }
  if (a instanceof OMap) {
    if (!(b instanceof OMap) || a.m.size !== b.m.size) return false;
    var same = true;
    a.m.forEach(function (x, k) {
      if (same && (!b.m.has(k) || !veq(x, b.m.get(k)))) same = false;
    });
    return same;
  }
  if (a instanceof Col) return b instanceof Col && a.theme === b.theme && a.argb === b.argb && veq(a.alpha, b.alpha);
  if (a instanceof Gradient) {
    return b instanceof Gradient && a.radial === b.radial && veq(a.coords, b.coords) && a.colors.length === b.colors.length &&
      a.colors.every(function (c, j) {
        return veq(c, b.colors[j]);
      });
  }
  return false;
}

/** A key for hashing plain values (unique, distinct); null for values compared the slow way. */
function hashKey(v) {
  if (v === null) return "n";
  switch (typeof v) {
    case "number":
      return "d" + (v === 0 && 1 / v < 0 ? "-0" : String(v));
    case "string":
      return "s" + v;
    case "boolean":
      return v ? "t" : "f";
  }
  return null;
}

/** Kotlin's distinct(): first of each, by structural equality. */
function distinct(items) {
  var seen = new Set();
  var others = [];
  var out = [];
  for (var i = 0; i < items.length; i++) {
    var v = items[i];
    var k = hashKey(v);
    if (k !== null) {
      if (seen.has(k)) continue;
      seen.add(k);
    } else {
      var dup = false;
      for (var j = 0; j < others.length; j++) {
        if (veq(others[j], v)) {
          dup = true;
          break;
        }
      }
      if (dup) continue;
      others.push(v);
    }
    out.push(v);
  }
  return out;
}

function indexOfValue(items, v) {
  for (var i = 0; i < items.length; i++) if (veq(items[i], v)) return i;
  return -1;
}

/** Parses #rgb, #rrggbb and #rrggbbaa (CSS order) into ARGB, as omalauncher's parseHex. */
function parseHex(hex) {
  var h = startsWith(hex, "#") ? hex.substring(1) : hex;
  var full;
  if (h.length === 3) full = h.charAt(0) + h.charAt(0) + h.charAt(1) + h.charAt(1) + h.charAt(2) + h.charAt(2) + "ff";
  else if (h.length === 6) full = h + "ff";
  else if (h.length === 8) full = h;
  else return null;
  if (!/^[0-9a-fA-F]{8}$/.test(full)) return null;
  var rgba = parseInt(full, 16);
  var a = rgba % 256;
  var rgb = Math.floor(rgba / 256);
  return ((a << 24) | rgb) | 0;
}

var argbStrings = new Map();

/** A color as Qt writes it: #rrggbb when opaque, #aarrggbb otherwise. */
function argbString(argb) {
  var s = argbStrings.get(argb);
  if (s !== undefined) return s;
  var h = hex8(argb);
  s = h.substring(0, 2) === "ff" ? "#" + h.substring(2) : "#" + h;
  if (argbStrings.size > 4096) argbStrings.clear();
  argbStrings.set(argb, s);
  return s;
}

/** A host's color (Qt's "#rrggbb" / "#aarrggbb", "#rgb", or an ARGB number) as ARGB, or null. */
function hostArgb(c) {
  if (c === null || c === undefined) return null;
  if (typeof c === "number") return c | 0;
  if (typeof c === "object" && typeof c.toString === "function" && !(typeof c === "string")) c = String(c);
  if (typeof c !== "string") return null;
  var h = startsWith(c, "#") ? c.substring(1) : c;
  if (!/^[0-9a-fA-F]+$/.test(h)) return null;
  if (h.length === 3) h = h.charAt(0) + h.charAt(0) + h.charAt(1) + h.charAt(1) + h.charAt(2) + h.charAt(2);
  if (h.length === 6) return (0xff000000 | parseInt(h, 16)) | 0;
  if (h.length === 8) return parseInt(h, 16) | 0;
  return null;
}

/** Plain JavaScript data (JSON-like, from a host) as values. */
function fromPlain(x) {
  if (x === null || x === undefined) return null;
  switch (typeof x) {
    case "number":
    case "string":
    case "boolean":
      return x;
    case "function":
      return null;
  }
  if (Array.isArray(x)) {
    var out = [];
    for (var i = 0; i < x.length; i++) out.push(fromPlain(x[i]));
    return out;
  }
  if (x instanceof OMap || x instanceof Col || x instanceof Gradient || x instanceof Fn) return x;
  if (x instanceof Map) {
    var mm = new Map();
    x.forEach(function (v, k) {
      mm.set(String(k), fromPlain(v));
    });
    return new OMap(mm);
  }
  if (x instanceof Date) return x.getTime() / 1000;
  var m = new Map();
  var keys = Object.keys(x);
  for (var j = 0; j < keys.length; j++) m.set(keys[j], fromPlain(x[keys[j]]));
  return new OMap(m);
}

function setField(o, k, v) {
  if (k === "__proto__") Object.defineProperty(o, k, { value: v, enumerable: true, writable: true, configurable: true });
  else o[k] = v;
}

// ---------------------------------------------------------------------------------------------
// JSON: read straight into values, and written back
// ---------------------------------------------------------------------------------------------

var JSON_MAX_DEPTH = 512;

function JsonReader(s) {
  this.s = s;
  this.i = 0;
  this.depth = 0;
}

JsonReader.prototype.fail = function (msg) {
  throw new WidgetError("json: " + msg + " at " + this.i);
};

JsonReader.prototype.skip = function () {
  while (this.i < this.s.length && isWsCode(this.s.charCodeAt(this.i))) this.i++;
};

JsonReader.prototype.value = function () {
  var s = this.s;
  this.skip();
  if (this.i >= s.length) this.fail("unexpected end");
  if (this.depth >= JSON_MAX_DEPTH) this.fail("nested too deeply");
  this.depth++;
  var c = s.charAt(this.i);
  var out;
  if (c === "{") {
    this.i++;
    var fields = new Map();
    this.skip();
    if (s.charAt(this.i) === "}") {
      this.i++;
    } else {
      for (;;) {
        this.skip();
        if (s.charAt(this.i) !== "\"") this.fail("expected key");
        var key = this.string();
        this.skip();
        if (s.charAt(this.i++) !== ":") this.fail("expected ':'");
        fields.set(key, this.value());
        this.skip();
        var sep = s.charAt(this.i++);
        if (sep === ",") continue;
        if (sep === "}") break;
        this.fail("expected ',' or '}'");
      }
    }
    out = new OMap(fields);
  } else if (c === "[") {
    this.i++;
    var items = [];
    this.skip();
    if (s.charAt(this.i) === "]") {
      this.i++;
    } else {
      for (;;) {
        items.push(this.value());
        this.skip();
        var sep2 = s.charAt(this.i++);
        if (sep2 === ",") continue;
        if (sep2 === "]") break;
        this.fail("expected ',' or ']'");
      }
    }
    out = items;
  } else if (c === "\"") {
    out = this.string();
  } else if (c === "t") {
    out = this.word("true", true);
  } else if (c === "f") {
    out = this.word("false", false);
  } else if (c === "n") {
    out = this.word("null", null);
  } else {
    if (c !== "-" && !isDigit(c)) this.fail("unexpected '" + c + "'");
    var start = this.i;
    this.i++;
    while (this.i < s.length && (isDigit(s.charAt(this.i)) || ".eE+-".indexOf(s.charAt(this.i)) >= 0)) this.i++;
    var n = toDoubleOrNull(s.substring(start, this.i));
    if (n === null) this.fail("bad number");
    out = n;
  }
  this.depth--;
  return out;
};

JsonReader.prototype.word = function (w, v) {
  if (!startsWith(this.s, w, this.i)) this.fail("unexpected token");
  this.i += w.length;
  return v;
};

JsonReader.prototype.string = function () {
  var s = this.s;
  this.i++;
  var out = "";
  var from = this.i;
  for (;;) {
    if (this.i >= s.length) this.fail("unterminated string");
    var c = s.charAt(this.i++);
    if (c === "\"") return out + s.substring(from, this.i - 1);
    if (c === "\\") {
      out += s.substring(from, this.i - 1);
      var e = s.charAt(this.i++);
      if (e === "n") out += "\n";
      else if (e === "t") out += "\t";
      else if (e === "r") out += "\r";
      else if (e === "b") out += "\b";
      else if (e === "f") out += "\f";
      else if (e === "u") {
        var hex = s.substring(this.i, Math.min(this.i + 4, s.length));
        if (!/^[+-]?[0-9a-fA-F]+$/.test(hex)) this.fail("bad escape");
        out += String.fromCharCode(parseInt(hex, 16) & 0xffff);
        this.i += 4;
      } else if (e === "") this.fail("unterminated string");
      else out += e;
      from = this.i;
    }
  }
};

function jsonQuote(s) {
  var out = "\"";
  for (var i = 0; i < s.length; i++) {
    var c = s.charAt(i);
    var code = s.charCodeAt(i);
    if (c === "\"") out += "\\\"";
    else if (c === "\\") out += "\\\\";
    else if (c === "\n") out += "\\n";
    else if (c === "\r") out += "\\r";
    else if (c === "\t") out += "\\t";
    else if (code < 32) out += "\\u" + ("000" + code.toString(16)).slice(-4);
    else out += c;
  }
  return out + "\"";
}

function jsonWrite(v, out) {
  if (v === null) {
    out.push("null");
  } else if (typeof v === "boolean") {
    out.push(v ? "true" : "false");
  } else if (typeof v === "number") {
    out.push(isFinite(v) ? numStr(v) : "null");
  } else if (typeof v === "string") {
    out.push(jsonQuote(v));
  } else if (Array.isArray(v)) {
    out.push("[");
    for (var i = 0; i < v.length; i++) {
      if (i > 0) out.push(",");
      if (!jsonWrite(v[i], out)) return false;
    }
    out.push("]");
  } else if (v instanceof OMap) {
    out.push("{");
    var ok = true;
    var first = true;
    v.m.forEach(function (x, k) {
      if (!ok) return;
      if (!first) out.push(",");
      first = false;
      out.push(jsonQuote(k));
      out.push(":");
      if (!jsonWrite(x, out)) ok = false;
    });
    if (!ok) return false;
    out.push("}");
  } else {
    return false;
  }
  return true;
}

var Json = {
  parse: function (text) {
    var r = new JsonReader(text);
    var v = r.value();
    r.skip();
    if (r.i < r.s.length) r.fail("trailing text");
    return v;
  },
  /** JSON if it parses, otherwise the text itself. */
  parseOrText: function (text) {
    try {
      return Json.parse(ktTrim(text));
    } catch (e) {
      return text;
    }
  },
  /** JSON text for [v], or null if it holds something JSON can't (colors, gradients, functions). */
  write: function (v) {
    var out = [];
    return jsonWrite(v, out) ? out.join("") : null;
  },
};

// ---------------------------------------------------------------------------------------------
// Shell words: which programs a command runs, and where a value may go into it
// ---------------------------------------------------------------------------------------------

var VALUE = "‹value›";
var NUMBER = "‹number›";

var SH_KEYWORDS = new Set([
  "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case", "esac", "in",
  "function", "select", "time", "!", "[[", "]]", "{", "}",
]);
var SH_BUILTINS = new Set([
  "cd", "echo", "printf", "read", "local", "export", "return", "exit", "set", "unset", "shift", "trap",
  "test", "[", "true", "false", "source", ".", "eval", "wait", "type", "declare", "typeset", "let", ":",
  "mapfile", "readarray", "pwd", "kill", "alias", "unalias", "break", "continue", "hash", "shopt", "umask",
  "ulimit", "getopts", "jobs", "fg", "bg", "disown", "builtin", "command", "exec", "caller", "compgen", "complete",
]);
var SH_WRAPPERS = new Set(["exec", "command", "builtin", "time", "nice", "nohup", "sudo", "env", "timeout", "xargs", "stdbuf"]);
var SH_NAME = /^[A-Za-z_][A-Za-z0-9_.+-]*$/;

var ShellWords = {
  /**
   * Whether bash reads every VALUE in [shape] as the quoted word sh(...) made it: not inside quotes,
   * not in a comment, and not in a heredoc.
   */
  quotable: function (shape) {
    if (shape.indexOf(VALUE) < 0) return true;
    if (shape.indexOf("<<") >= 0) return false;
    var quote = null;
    var comment = false;
    var i = 0;
    while (i < shape.length) {
      if (startsWith(shape, VALUE, i)) {
        if (quote !== null || comment) return false;
        i += VALUE.length;
        continue;
      }
      var c = shape.charAt(i);
      if (comment) {
        if (c === "\n") comment = false;
      } else if (quote === "'") {
        if (c === "'") quote = null;
      } else if (quote !== null) {
        if (c === "\\") i++;
        else if (c === quote || (quote === "$" && c === "'")) quote = null;
      } else if (c === "\\") {
        i++;
      } else if (c === "$" && shape.charAt(i + 1) === "'") {
        quote = "$";
        i++;
      } else if (c === "'" || c === "\"" || c === "`") {
        quote = c;
      } else if (c === "#" && (i === 0 || isWs(shape.charAt(i - 1)) || ";&|(".indexOf(shape.charAt(i - 1)) >= 0)) {
        comment = true;
      }
      i++;
    }
    return true;
  },

  programs: function (script) {
    var functions = new Set();
    var fre = /^\s*(?:function\s+)?([A-Za-z_][A-Za-z0-9_-]*)\s*\(\s*\)/gm;
    var m;
    while ((m = fre.exec(script)) !== null) {
      functions.add(m[1]);
      if (m[0].length === 0) fre.lastIndex++;
    }
    var out = [];
    var seen = new Set();
    var segs = shSegments(shWithoutHeredocs(script));
    for (var i = 0; i < segs.length; i++) {
      var word = shFirstProgram(segs[i]);
      if (word === null) continue;
      var name = word.substring(word.lastIndexOf("/") + 1);
      if (!functions.has(name) && !SH_BUILTINS.has(name) && !SH_KEYWORDS.has(name) && SH_NAME.test(name) && !seen.has(name)) {
        seen.add(name);
        out.push(name);
      }
    }
    return out;
  },
};

function shWithoutHeredocs(script) {
  var out = "";
  var end = null;
  var lines = ktLines(script);
  var hre = /<<-?\s*['"]?([A-Za-z_][A-Za-z0-9_]*)['"]?/;
  for (var i = 0; i < lines.length; i++) {
    var line = lines[i];
    if (end !== null) {
      if (ktTrim(line) === end) end = null;
      continue;
    }
    out += line + "\n";
    var m = hre.exec(line);
    if (m) end = m[1];
  }
  return out;
}

function shSegments(s) {
  var out = [];
  var cur = "";
  function cut() {
    if (!isBlank(cur)) out.push(cur);
    cur = "";
  }
  var i = 0;
  var inDouble = false;
  var outer = [];
  while (i < s.length) {
    var c = s.charAt(i);
    if (c === "\\") {
      cur += " ";
      i += 2;
      continue;
    } else if (!inDouble && c === "'") {
      var close = s.indexOf("'", i + 1);
      if (close < 0) close = s.length;
      cur += " _ ";
      i = close + 1;
      continue;
    } else if (c === "\"") {
      inDouble = !inDouble;
      cur += " _ ";
    } else if (!inDouble && c === "#" && (i === 0 || isWs(s.charAt(i - 1)))) {
      while (i < s.length && s.charAt(i) !== "\n") i++;
      cut();
      continue;
    } else if (c === "$" && startsWith(s, "((", i + 1)) {
      var depth = 0;
      i++;
      while (i < s.length) {
        if (s.charAt(i) === "(") depth++;
        else if (s.charAt(i) === ")" && --depth === 0) break;
        i++;
      }
      cur += " _ ";
      i++;
      continue;
    } else if (c === "$" && s.charAt(i + 1) === "(") {
      cut();
      outer.push(inDouble);
      inDouble = false;
      i += 2;
      continue;
    } else if (!inDouble && c === ")" && outer.length > 0) {
      cut();
      inDouble = outer.pop();
    } else if (c === "`") {
      cut();
    } else if (inDouble) {
      // Inside double quotes only $(...) matters; everything else is text.
    } else if (";&|\n(){}".indexOf(c) >= 0) {
      cut();
    } else {
      cur += c;
    }
    i++;
  }
  cut();
  return out;
}

function shFirstProgram(segment) {
  var words = ktTrim(segment).split(/[ \t\n\u000B\f\r]+/).filter(function (w) {
    return w.length > 0;
  });
  var afterWrapper = false;
  for (var i = 0; i < words.length; i++) {
    var w = words[i];
    if (startsWith(w, "/")) w = w.substring(w.lastIndexOf("/") + 1);
    if (w.length === 0) return null;
    if (w === "_") return null;
    if (w.indexOf("=") >= 0 && !startsWith(w, "=")) continue;
    if (startsWith(w, ">") || startsWith(w, "<") || (isDigit(w.charAt(0)) && (w.indexOf(">") >= 0 || w.indexOf("<") >= 0))) continue;
    if (w === "for" || w === "select" || w === "case") return null;
    if (SH_KEYWORDS.has(w)) continue;
    if (afterWrapper && (startsWith(w, "-") || isDigit(w.charAt(0)))) continue;
    if (SH_WRAPPERS.has(w)) {
      afterWrapper = true;
      continue;
    }
    if (startsWith(w, "$")) return null;
    return w;
  }
  return null;
}

/** [s] in single quotes, each ' in it closed, escaped and reopened: bash reads it back as one word, exactly [s]. */
function shQuote(s) {
  return "'" + replaceAllText(s, "'", "'\\''") + "'";
}

/** Java's URLEncoder.encode(s, "UTF-8") with + as %20: one URL component. */
function urlEncode(s) {
  var clean = s.replace(/[\ud800-\udbff](?![\udc00-\udfff])|(^|[^\ud800-\udbff])[\udc00-\udfff]/g, function (m, pre) {
    return (pre || "") + "?";
  });
  return encodeURIComponent(clean).replace(/[!'()~]/g, function (c) {
    return "%" + c.charCodeAt(0).toString(16).toUpperCase();
  });
}

// ---------------------------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------------------------

var TWO = new Set(["==", "!=", "<=", ">=", "&&", "||", "??", "=>"]);
var ONE = "{}()[],;:.?=<>+-*/%!";

function Token(type, txt, pos, nl, numv, pair, parts) {
  this.type = type; // "Ident" | "Num" | "Str" | "Punct" | "Eof"
  this.text = txt;
  this.pos = pos;
  this.nl = nl;
  this.num = numv === undefined ? 0 : numv;
  this.pair = pair || null;
  this.parts = parts || [];
}

Token.prototype.isP = function (p) {
  return this.type === "Punct" && this.text === p;
};

Token.prototype.isId = function (w) {
  return this.type === "Ident" && this.text === w;
};

Token.prototype.toString = function () {
  if (this.type === "Eof") return "end of file";
  if (this.type === "Str") return "string";
  return "'" + this.text + "'";
};

/** Kotlin's trimIndent(): drop blank first and last lines and the indent all other lines share. */
function trimIndent(s) {
  var lines = ktLines(s);
  var min = null;
  for (var i = 0; i < lines.length; i++) {
    var l = lines[i];
    if (isBlank(l)) continue;
    var w = 0;
    while (w < l.length && isWsCode(l.charCodeAt(w))) w++;
    if (min === null || w < min) min = w;
  }
  if (min === null) min = 0;
  var out = [];
  var last = lines.length - 1;
  for (var j = 0; j < lines.length; j++) {
    if ((j === 0 || j === last) && isBlank(lines[j])) continue;
    out.push(lines[j].substring(min));
  }
  return out.join("\n");
}

function Lexer(src, i, end) {
  this.src = src;
  this.i = i || 0;
  this.end = end === undefined ? src.length : end;
  this.out = [];
  this.nl = false;
}

Lexer.prototype.add = function (t) {
  this.out.push(t);
  this.nl = false;
};

Lexer.prototype.run = function () {
  var src = this.src;
  for (;;) {
    this.skipSpace();
    if (this.i >= this.end) {
      this.out.push(new Token("Eof", "", this.end, true));
      return this.out;
    }
    var start = this.i;
    var c = src.charAt(this.i);
    if (isLetter(c) || c === "_") {
      while (this.i < this.end && (isLetterOrDigit(src.charAt(this.i)) || src.charAt(this.i) === "_")) this.i++;
      this.add(new Token("Ident", src.substring(start, this.i), start, this.nl));
    } else if (c >= "0" && c <= "9") {
      this.number();
    } else if (c === "#") {
      // #7aa2f7: a color literal.
      this.i++;
      while (this.i < this.end && isLetterOrDigit(src.charAt(this.i))) this.i++;
      if (parseHex(src.substring(start, this.i)) === null) throw new CompileError("bad color '" + src.substring(start, this.i) + "'", start);
      this.add(new Token("Num", src.substring(start, this.i), start, this.nl));
    } else if (c === "\"" && startsWith(src, "\"\"\"", this.i)) {
      this.rawString();
    } else if (c === "\"") {
      this.string();
    } else if (c === "'") {
      this.singleQuoted();
    } else {
      var two = this.i + 1 < this.end ? src.substring(this.i, this.i + 2) : "";
      var p = TWO.has(two) ? two : c;
      if (p.length === 1 && ONE.indexOf(c) < 0) throw new CompileError("unexpected character '" + c + "'", this.i);
      this.i += p.length;
      this.add(new Token("Punct", p, start, this.nl));
    }
  }
};

Lexer.prototype.skipSpace = function () {
  var src = this.src;
  while (this.i < this.end) {
    var code = src.charCodeAt(this.i);
    if (code === 10) {
      this.nl = true;
      this.i++;
    } else if (isWsCode(code)) {
      this.i++;
    } else if (startsWith(src, "//", this.i)) {
      while (this.i < this.end && src.charCodeAt(this.i) !== 10) this.i++;
    } else if (startsWith(src, "/*", this.i)) {
      var close = src.indexOf("*/", this.i + 2);
      if (close < 0 || close >= this.end) throw new CompileError("unterminated comment", this.i);
      if (src.substring(this.i, close).indexOf("\n") >= 0) this.nl = true;
      this.i = close + 2;
    } else {
      return;
    }
  }
};

Lexer.prototype.digits = function () {
  var src = this.src;
  var start = this.i;
  // ASCII only, as omalauncher: other scripts' digits can't be read as a number.
  while (this.i < this.end && (isAsciiDigit(src.charAt(this.i)) || src.charAt(this.i) === "_")) this.i++;
  if (this.i < this.end && src.charAt(this.i) === "." && isAsciiDigit(src.charAt(this.i + 1))) {
    this.i++;
    while (this.i < this.end && isAsciiDigit(src.charAt(this.i))) this.i++;
  }
  return parseFloat(src.substring(start, this.i).split("_").join(""));
};

Lexer.prototype.number = function () {
  var src = this.src;
  var start = this.i;
  if (startsWith(src, "0x", this.i)) {
    this.i += 2;
    var s = this.i;
    while (this.i < this.end && isLetterOrDigit(src.charAt(this.i))) this.i++;
    var hex = src.substring(s, this.i);
    var digits = hex.replace(/^0+/, "");
    if (!/^[0-9a-fA-F]+$/.test(hex) || digits.length > 16 || (digits.length === 16 && parseInt(digits.charAt(0), 16) >= 8)) {
      throw new CompileError("bad hex number", start);
    }
    this.add(new Token("Num", src.substring(start, this.i), start, this.nl, parseInt(hex, 16)));
    return;
  }
  var v = this.digits();
  // 3x2: a size in grid cells.
  if (this.i + 1 < this.end && src.charAt(this.i) === "x" && isAsciiDigit(src.charAt(this.i + 1))) {
    this.i++;
    var h = this.digits();
    this.add(new Token("Num", src.substring(start, this.i), start, this.nl, v, [v, h]));
    return;
  }
  // Durations become seconds: 500ms, 2s, 5m, 1h. Angles: 90deg stays degrees.
  var unitStart = this.i;
  while (this.i < this.end && isLetter(src.charAt(this.i))) this.i++;
  var unit = src.substring(unitStart, this.i);
  if (unit === "") {
    // a plain number
  } else if (unit === "ms") v /= 1000;
  else if (unit === "s" || unit === "deg" || unit === "dp" || unit === "px") {
    // as written
  } else if (unit === "m" || unit === "min") v *= 60;
  else if (unit === "h") v *= 3600;
  else throw new CompileError("unknown unit '" + unit + "'", unitStart);
  this.add(new Token("Num", src.substring(start, this.i), start, this.nl, v));
};

Lexer.prototype.escape = function () {
  var e = this.src.charAt(this.i + 1);
  if (this.i + 1 >= this.src.length) throw new CompileError("unterminated string", this.i);
  this.i += 2;
  switch (e) {
    case "n":
      return "\n";
    case "t":
      return "\t";
    case "r":
      return "\r";
    case "0":
      return "\u0000";
    case "e":
      return "\u001b";
  }
  return e;
};

Lexer.prototype.string = function () {
  var src = this.src;
  var start = this.i;
  this.i++;
  var parts = [];
  var buf = "";
  for (;;) {
    if (this.i >= this.end || src.charCodeAt(this.i) === 10) throw new CompileError("unterminated string", start);
    var c = src.charAt(this.i);
    if (c === "\"") {
      this.i++;
      break;
    } else if (c === "\\") {
      buf += this.escape();
    } else if (c === "$" && src.charAt(this.i + 1) === "{") {
      if (buf.length > 0) {
        parts.push({ lit: buf });
        buf = "";
      }
      var codeStart = this.i + 2;
      this.i = this.matchBrace(codeStart);
      parts.push({ start: codeStart, end: this.i });
      this.i++;
    } else {
      buf += c;
      this.i++;
    }
  }
  if (buf.length > 0 || parts.length === 0) parts.push({ lit: buf });
  this.add(new Token("Str", src.substring(start, this.i), start, this.nl, 0, null, parts));
};

/** Index of the } closing a ${, skipping nested braces and strings. */
Lexer.prototype.matchBrace = function (from) {
  var src = this.src;
  var depth = 0;
  var j = from;
  while (j < this.end) {
    var c = src.charAt(j);
    if (c === "{") depth++;
    else if (c === "}") {
      if (depth === 0) return j;
      depth--;
    } else if (c === "\"" || c === "'") {
      var q = c;
      j++;
      while (j < this.end && src.charAt(j) !== q) {
        if (src.charAt(j) === "\\") j++;
        j++;
      }
    } else if (c === "\n") {
      throw new CompileError("unterminated ${", from - 2);
    }
    j++;
  }
  throw new CompileError("unterminated ${", from - 2);
};

/** 'text': no interpolation and may span lines, handy for shell commands and scripts full of $ and ". */
Lexer.prototype.singleQuoted = function () {
  var src = this.src;
  var start = this.i;
  this.i++;
  var buf = "";
  for (;;) {
    if (this.i >= this.end) throw new CompileError("unterminated string", start);
    var c = src.charAt(this.i);
    if (c === "'") {
      this.i++;
      break;
    } else if (c === "\\" && (src.charAt(this.i + 1) === "'" || src.charAt(this.i + 1) === "\\")) {
      buf += src.charAt(this.i + 1);
      this.i += 2;
    } else {
      buf += c;
      this.i++;
    }
  }
  this.add(new Token("Str", src.substring(start, this.i), start, this.nl, 0, null, [{ lit: buf }]));
};

/** """multi-line text""" taken literally, for shaders and long scripts. */
Lexer.prototype.rawString = function () {
  var src = this.src;
  var start = this.i;
  var close = src.indexOf("\"\"\"", this.i + 3);
  if (close < 0 || close >= this.end) throw new CompileError("unterminated \"\"\" string", start);
  var body = trimIndent(src.substring(this.i + 3, close));
  if (startsWith(body, "\n")) body = body.substring(1);
  this.i = close + 3;
  this.add(new Token("Str", src.substring(start, this.i), start, this.nl, 0, null, [{ lit: body }]));
};

// ---------------------------------------------------------------------------------------------
// Parser: recursive descent. Items need no separators: a new item starts wherever the previous
// expression can't continue, and ( and [ only continue an expression on the same line.
// ---------------------------------------------------------------------------------------------

var KIND_WORDS = ["widget", "face", "app", "panel"];
var BLOCK_DECLS = new Set(["meta", "requires"]);
var DECLS = new Set(["source", "state", "let", "asset", "component", "meta", "requires"]);
var TRIGGER_WORDS = new Set(["every", "at", "when", "on"]);

/** Nesting deeper than this fails as "too deeply nested", as omalauncher's stack overflow does. */
var MAX_NESTING = 400;

function Parser(src, tokens) {
  this.src = src;
  this.tokens = tokens;
  this.p = 0;
  this.lastEnd = 0;
  this.depth = 0;
}

function parseOwl(src) {
  return new Parser(src, new Lexer(src).run()).widget();
}

Parser.prototype.t = function () {
  return this.tokens[this.p];
};

Parser.prototype.peek = function (n) {
  var k = this.p + (n === undefined ? 1 : n);
  return this.tokens[Math.min(k, this.tokens.length - 1)];
};

Parser.prototype.next = function () {
  var tok = this.tokens[this.p++];
  this.lastEnd = tok.pos + tok.text.length;
  return tok;
};

Parser.prototype.fail = function (msg, at) {
  throw new CompileError(msg, (at || this.t()).pos);
};

Parser.prototype.expect = function (type) {
  if (this.t().type !== type) this.fail("expected " + type.toLowerCase() + ", found " + this.t());
};

Parser.prototype.punct = function (s) {
  if (!this.t().isP(s)) this.fail("expected '" + s + "', found " + this.t());
  return this.next();
};

Parser.prototype.accept = function (s) {
  if (this.t().isP(s)) {
    this.next();
    return true;
  }
  return false;
};

/** A trailing `persist` on the same line as a state or let. */
Parser.prototype.persist = function () {
  var t = this.t();
  if (t.isId("persist") && !t.nl) {
    this.next();
    return true;
  }
  return false;
};

Parser.prototype.ident = function (what) {
  if (this.t().type !== "Ident") this.fail("expected " + (what || "name") + ", found " + this.t());
  return this.next().text;
};

Parser.prototype.nest = function () {
  if (++this.depth > MAX_NESTING) throw new CompileError("too deeply nested", 0);
};

Parser.prototype.widget = function () {
  var t = this.t();
  var kind = null;
  for (var i = 0; i < KIND_WORDS.length; i++) if (t.isId(KIND_WORDS[i])) kind = KIND_WORDS[i];
  if (kind === null) this.fail("an owl file starts with: widget \"name\" {, face \"name\" {, app \"name\" { or panel \"name\" {");
  this.next();
  var name = this.t().type === "Str" ? this.literalString(this.next()) : null;
  this.punct("{");
  var body = this.body(true);
  this.punct("}");
  this.expect("Eof");
  return { name: name, body: body, kind: kind };
};

Parser.prototype.literalString = function (tok) {
  if (tok.parts.length === 1 && tok.parts[0].lit !== undefined) return tok.parts[0].lit;
  this.fail("expected a plain string", tok);
};

function emptyBody() {
  return { props: [], handlers: [], animations: [], items: [], decls: [] };
}

/** Items until the closing brace (not consumed). */
Parser.prototype.body = function (top) {
  this.nest();
  var b = emptyBody();
  while (!this.t().isP("}") && this.t().type !== "Eof") {
    if (this.accept(";")) continue;
    var start = this.t();
    if (start.type !== "Ident") this.fail("expected a property, node or declaration, found " + start);
    var word = start.text;
    var after = this.peek();
    if (TRIGGER_WORDS.has(word) && !after.isP(":") && !after.isP("{")) {
      if (!top) this.fail("'" + word + "' is only allowed at the top of the widget");
      this.next();
      var e = this.expr();
      // `on x first { }`: for x's first value too.
      var first = word === "on" && this.t().type === "Ident" && this.t().text === "first";
      if (first) this.next();
      if (!this.t().isP("{")) this.fail("expected '{' with the statements to run: " + word + " ... { ... }");
      var hstart = this.t().pos;
      var stmts = this.handler();
      b.decls.push({ t: "trigger", kind: word, name: word, expr: e, stmts: stmts, pos: start.pos, first: first, code: this.src.substring(hstart, this.lastEnd) });
    } else if (word === "if") {
      b.items.push(this.ifItem());
    } else if (word === "for") {
      b.items.push(this.forItem());
    } else if (word === "animate" && after.type === "Ident") {
      this.next();
      var prop = this.ident("property to animate");
      this.punct(":");
      b.animations.push({ name: prop, value: this.expr(), pos: start.pos });
    } else if (word === "let" && !top && after.type === "Ident") {
      this.next();
      var lname = this.ident();
      this.punct("=");
      b.items.push({ t: "let", name: lname, value: this.expr(), pos: start.pos });
    } else if (DECLS.has(word) && (after.type === "Ident" || (BLOCK_DECLS.has(word) && after.isP("{")))) {
      if (!top) this.fail("'" + word + "' is only allowed at the top of the widget");
      b.decls.push(this.decl());
    } else if (after.isP(":")) {
      this.next();
      this.next();
      if (startsWith(word, "on") && word.length > 2 && isUpper(word.charAt(2))) {
        var cstart = this.t().pos;
        var hs = this.handler();
        b.handlers.push({ name: word, stmts: hs, pos: start.pos, code: this.src.substring(cstart, this.lastEnd) });
      } else {
        b.props.push({ name: word, value: this.expr(), pos: start.pos });
      }
    } else if (after.isP("{")) {
      this.next();
      this.next();
      var nb = this.body(false);
      this.punct("}");
      b.items.push({ t: "node", type: word, body: nb, pos: start.pos });
    } else if (after.isP("(") && !after.nl) {
      var call = this.primary();
      if (call.t !== "call") this.fail("expected a call", start);
      var cb = null;
      if (this.t().isP("{") && !this.t().nl) {
        this.next();
        cb = this.body(false);
        this.punct("}");
      }
      b.items.push({ t: "call", call: call, body: cb, pos: start.pos });
    } else {
      this.fail("expected ':' or '{' after '" + word + "'", after);
    }
  }
  this.depth--;
  return b;
};

Parser.prototype.ifItem = function () {
  this.nest();
  var pos = this.next().pos;
  var cond = this.expr();
  this.punct("{");
  var then = this.body(false);
  this.punct("}");
  var orElse = null;
  if (this.t().isId("else")) {
    this.next();
    if (this.t().isId("if")) {
      var nested = this.ifItem();
      orElse = emptyBody();
      orElse.items.push(nested);
    } else {
      this.punct("{");
      orElse = this.body(false);
      this.punct("}");
    }
  }
  this.depth--;
  return { t: "if", cond: cond, then: then, orElse: orElse, pos: pos };
};

Parser.prototype.forItem = function () {
  var pos = this.next().pos;
  var name = this.ident("loop variable");
  var index = this.accept(",") ? this.ident("index variable") : null;
  if (!this.t().isId("in")) this.fail("expected 'in'");
  this.next();
  var list = this.expr();
  var key = null;
  if (this.t().isId("key")) {
    this.next();
    key = this.expr();
  }
  this.punct("{");
  var b = this.body(false);
  this.punct("}");
  return { t: "for", name: name, index: index, list: list, key: key, body: b, pos: pos };
};

Parser.prototype.decl = function () {
  var kw = this.next();
  if (BLOCK_DECLS.has(kw.text)) {
    this.punct("{");
    var fields = [];
    while (!this.t().isP("}")) {
      if (this.accept(";") || this.accept(",")) continue;
      var pos = this.t().pos;
      var fname = this.ident(kw.text + " field");
      this.punct(":");
      fields.push({ name: fname, value: this.expr(), pos: pos });
    }
    this.punct("}");
    return kw.text === "meta" ? { t: "meta", name: "meta", fields: fields, pos: kw.pos } : { t: "requires", name: "requires", fields: fields, pos: kw.pos };
  }
  var name = this.ident();
  if (kw.text === "component") {
    if (!isUpper(name.charAt(0))) this.fail("component names start with a capital letter", kw);
    var params = [];
    if (this.accept("(")) {
      while (!this.t().isP(")")) {
        var param = this.ident("parameter");
        params.push([param, this.accept("=") ? this.expr() : null]);
        if (!this.accept(",")) break;
      }
      this.punct(")");
    }
    this.punct("{");
    var b = this.body(false);
    this.punct("}");
    return { t: "component", name: name, params: params, body: b, pos: kw.pos };
  }
  this.punct("=");
  if (kw.text === "state") {
    var init = this.expr();
    return { t: "state", name: name, init: init, pos: kw.pos, persist: this.persist() };
  }
  if (kw.text === "let") {
    var value = this.expr();
    return { t: "let", name: name, value: value, pos: kw.pos, persist: this.persist() };
  }
  if (kw.text === "asset") {
    if (!this.t().isId("base64")) this.fail("expected base64\"...\"");
    this.next();
    this.expect("Str");
    var raw = this.literalString(this.next());
    var b64 = "";
    for (var i = 0; i < raw.length; i++) if (!isWsCode(raw.charCodeAt(i))) b64 += raw.charAt(i);
    return { t: "asset", name: name, base64: b64, pos: kw.pos };
  }
  var e = this.expr();
  var d = { t: "source", name: name, expr: e, every: null, json: false, timeout: null, pos: kw.pos, status: false, optional: false };
  while (this.t().type === "Ident" && !this.t().nl) {
    var w = this.t().text;
    if (w === "every") {
      this.next();
      d.every = this.unary();
    } else if (w === "json") {
      this.next();
      d.json = true;
    } else if (w === "timeout") {
      this.next();
      d.timeout = this.unary();
    } else if (w === "status") {
      this.next();
      d.status = true;
    } else if (w === "optional") {
      this.next();
      d.optional = true;
    } else {
      break;
    }
  }
  return d;
};

Parser.prototype.handler = function () {
  return this.t().isP("{") ? this.block() : [this.stmt()];
};

Parser.prototype.block = function () {
  this.nest();
  this.punct("{");
  var out = [];
  while (!this.t().isP("}")) {
    if (this.accept(";")) continue;
    out.push(this.stmt());
  }
  this.punct("}");
  this.depth--;
  return out;
};

Parser.prototype.stmt = function () {
  var start = this.t();
  if (start.type === "Ident" && this.peek().isP("=")) {
    this.next();
    this.next();
    return { t: "assign", name: start.text, value: this.expr(), pos: start.pos };
  }
  // A state named if or let still assigns, above.
  if (start.isId("if")) {
    this.next();
    var cond = this.expr();
    if (!this.t().isP("{")) this.fail("expected '{' with the statements to run: if ... { ... }");
    var then = this.block();
    var orElse = [];
    if (this.t().isId("else")) {
      this.next();
      orElse = this.t().isId("if") ? [this.stmt()] : this.block();
    }
    return { t: "if", cond: cond, then: then, orElse: orElse, pos: start.pos };
  }
  if (start.isId("let") && this.peek().type === "Ident" && this.peek(2).isP("=")) {
    this.next();
    var name = this.next().text;
    this.next();
    return { t: "let", name: name, value: this.expr(), pos: start.pos };
  }
  var e = this.expr();
  if (e.t !== "call") this.fail("expected an assignment (x = ...) or an action like run(\"...\")", start);
  return { t: "do", call: e, pos: start.pos };
};

// Expressions, lowest precedence first. Each keeps where it starts (from) and ends (to) in the file.

var LEVELS = [
  new Set(["??"]),
  new Set(["||"]),
  new Set(["&&"]),
  new Set(["==", "!="]),
  new Set(["<", "<=", ">", ">="]),
  new Set(["+", "-"]),
  new Set(["*", "/", "%"]),
];

Parser.prototype.mk = function (node, start) {
  node.from = start;
  node.to = this.lastEnd;
  return node;
};

Parser.prototype.expr = function () {
  this.nest();
  var c = this.binary(0);
  if (this.t().isP("?")) {
    var q = this.next();
    var a = this.expr();
    this.punct(":");
    var b = this.expr();
    c = this.mk({ t: "cond", c: c, a: a, b: b, pos: q.pos }, c.from);
  }
  this.depth--;
  return c;
};

Parser.prototype.binary = function (level) {
  if (level === LEVELS.length) return this.unary();
  var left = this.binary(level + 1);
  while (this.t().type === "Punct" && LEVELS[level].has(this.t().text)) {
    var op = this.next();
    var right = this.binary(level + 1);
    left = this.mk({ t: "binary", op: op.text, a: left, b: right, pos: op.pos }, left.from);
  }
  return left;
};

Parser.prototype.unary = function () {
  if (this.t().isP("!") || this.t().isP("-")) {
    this.nest();
    var op = this.next();
    var e = this.unary();
    this.depth--;
    return this.mk({ t: "unary", op: op.text, e: e, pos: op.pos }, op.pos);
  }
  return this.postfix(this.primary());
};

Parser.prototype.postfix = function (start) {
  var e = start;
  for (;;) {
    if (this.t().isP(".")) {
      this.next();
      var nameTok = this.t();
      // list.0 as well as obj.field
      var name = this.t().type === "Num" ? this.next().text : this.ident("field name");
      if (this.t().isP("(") && !this.t().nl) {
        var a = this.args();
        e = this.mk({ t: "call", name: name, args: [e].concat(a[0]), named: a[1], pos: nameTok.pos }, e.from);
      } else {
        e = this.mk({ t: "member", e: e, name: name, pos: nameTok.pos }, e.from);
      }
    } else if (this.t().isP("[") && !this.t().nl) {
      var open = this.next();
      var index = this.expr();
      this.punct("]");
      e = this.mk({ t: "index", e: e, index: index, pos: open.pos }, e.from);
    } else {
      return e;
    }
  }
};

Parser.prototype.args = function () {
  this.punct("(");
  var args = [];
  var named = [];
  while (!this.t().isP(")")) {
    if (this.t().type === "Ident" && this.peek().isP(":")) {
      var name = this.next().text;
      this.next();
      named.push([name, this.expr()]);
    } else {
      if (named.length > 0) this.fail("positional arguments go before named ones");
      args.push(this.expr());
    }
    if (!this.accept(",")) break;
  }
  this.punct(")");
  return [args, named];
};

Parser.prototype.isLambdaAhead = function () {
  var t = this.t();
  if (t.type === "Ident") return this.peek().isP("=>");
  if (!t.isP("(")) return false;
  var n = 1;
  for (;;) {
    var tok = this.peek(n);
    if (tok.isP(")")) return this.peek(n + 1).isP("=>");
    if (tok.type === "Ident" || tok.isP(",")) n++;
    else return false;
  }
};

Parser.prototype.primary = function () {
  var tok = this.t();
  if (this.isLambdaAhead()) {
    var params = [];
    if (this.accept("(")) {
      while (!this.t().isP(")")) {
        params.push(this.ident("parameter"));
        if (!this.accept(",")) break;
      }
      this.punct(")");
    } else {
      params.push(this.ident());
    }
    this.punct("=>");
    var body = this.expr();
    return this.mk({ t: "lambda", params: params, body: body, pos: tok.pos }, tok.pos);
  }
  switch (tok.type) {
    case "Num":
      this.next();
      if (startsWith(tok.text, "#")) return this.mk({ t: "lit", v: new Col(null, parseHex(tok.text)), pos: tok.pos }, tok.pos);
      if (tok.pair !== null) return this.mk({ t: "lit", v: [tok.pair[0], tok.pair[1]], pos: tok.pos }, tok.pos);
      return this.mk({ t: "lit", v: tok.num, pos: tok.pos }, tok.pos);
    case "Str":
      this.next();
      return this.stringExpr(tok);
    case "Ident":
      this.next();
      if (tok.text === "true") return this.mk({ t: "lit", v: true, pos: tok.pos }, tok.pos);
      if (tok.text === "false") return this.mk({ t: "lit", v: false, pos: tok.pos }, tok.pos);
      if (tok.text === "null") return this.mk({ t: "lit", v: null, pos: tok.pos }, tok.pos);
      if (this.t().isP("(") && !this.t().nl) {
        var a = this.args();
        return this.mk({ t: "call", name: tok.text, args: a[0], named: a[1], pos: tok.pos }, tok.pos);
      }
      return this.mk({ t: "name", name: tok.text, pos: tok.pos }, tok.pos);
    case "Punct":
      if (tok.text === "(") {
        this.next();
        var inner = this.expr();
        this.punct(")");
        // The parentheses belong to its text, for program descriptions.
        inner = Object.assign({}, inner);
        inner.from = tok.pos;
        inner.to = this.lastEnd;
        return inner;
      }
      if (tok.text === "[") {
        this.next();
        var items = [];
        while (!this.t().isP("]")) {
          items.push(this.expr());
          if (!this.accept(",")) break;
        }
        this.punct("]");
        return this.mk({ t: "list", items: items, pos: tok.pos }, tok.pos);
      }
      if (tok.text === "{") {
        this.next();
        var entries = [];
        while (!this.t().isP("}")) {
          var key;
          if (this.t().type === "Ident") key = this.next().text;
          else if (this.t().type === "Str") key = this.literalString(this.next());
          else this.fail("expected a key");
          this.punct(":");
          entries.push([key, this.expr()]);
          if (!this.accept(",")) this.accept(";");
        }
        this.punct("}");
        return this.mk({ t: "map", entries: entries, pos: tok.pos }, tok.pos);
      }
      this.fail("expected a value, found " + tok);
      break;
    case "Eof":
      this.fail("expected a value, found end of file");
  }
  return null;
};

Parser.prototype.stringExpr = function (tok) {
  if (tok.parts.length === 1 && tok.parts[0].lit !== undefined) return this.mk({ t: "lit", v: tok.parts[0].lit, pos: tok.pos }, tok.pos);
  var parts = [];
  for (var i = 0; i < tok.parts.length; i++) {
    var part = tok.parts[i];
    if (part.lit !== undefined) {
      parts.push({ t: "lit", v: part.lit, pos: tok.pos, from: tok.pos, to: tok.pos });
    } else {
      var sub = new Parser(this.src, new Lexer(this.src, part.start, part.end).run());
      sub.depth = this.depth;
      var e = sub.expr();
      sub.expect("Eof");
      parts.push(e);
    }
  }
  var end = tok.pos + tok.text.length;
  return { t: "interp", parts: parts, pos: tok.pos, from: tok.pos, to: end };
};

/** What a file says it is by its first word, without compiling it: widget, face or app. */
function kindOf(src) {
  var m = /^(?:\s+|\/\/[^\n]*|\/\*[\s\S]*?\*\/)*([A-Za-z_]\w*)/.exec(String(src));
  if (m && KIND_WORDS.indexOf(m[1]) >= 0) return m[1];
  return "widget";
}

// ---------------------------------------------------------------------------------------------
// Schema: nodes and their properties, drawing calls, handlers, sources, actions, and the owl
// version each arrived in. The compiler checks widgets against these tables.
// ---------------------------------------------------------------------------------------------

/** The language version this core implements; widgets that need a newer one say so with meta { owl: N }. */
var LEVEL = 12;

function kind(props, children) {
  return { props: new Set(props), children: children };
}

var KINDS = new Map([
  ["Column", kind(["gap", "align", "justify", "scroll", "lazy", "reverse"], "UI")],
  ["Row", kind(["gap", "align", "justify", "wrap"], "UI")],
  ["Flow", kind(["gap", "align", "justify"], "UI")],
  ["Box", kind(["align"], "UI")],
  ["Grid", kind(["columns", "gap", "lazy", "reverse"], "UI")],
  ["Text", kind(["text", "style", "color", "fontSize", "bold", "italic", "font", "align", "maxLines", "minLines", "spans", "fontWeight", "letterSpacing"], "NONE")],
  ["Image", kind(["src", "fit", "tint", "label"], "NONE")],
  ["Button", kind(["text", "color"], "NONE")],
  ["Progress", kind(["value", "max", "color", "track"], "NONE")],
  ["Ring", kind(["value", "max", "color", "track", "thickness", "start", "sweep"], "NONE")],
  ["Sparkline", kind(["values", "min", "max", "color", "area", "thickness"], "NONE")],
  ["Canvas", kind([], "DRAW")],
  ["Shader", kind(["code", "uniforms", "fallback"], "NONE")],
  ["Spacer", kind([], "NONE")],
  ["Terminal", kind(["command", "fontSize"], "NONE")],
  ["Slider", kind(["value", "min", "max", "step", "color", "track", "live"], "NONE")],
  ["Input", kind(["text", "placeholder", "color", "fontSize", "clear", "focus", "underline"], "NONE")],
  ["Popup", kind(["position", "gap", "align"], "UI")],
]);

var COMMON = new Set([
  "width", "height", "size", "fill", "weight", "padding", "background", "border", "borderColor",
  "radius", "opacity", "rotation", "scale", "offset", "clip", "visible", "frost",
]);

var ANIMATABLE = new Set(["opacity", "rotation", "scale", "value", "color", "background"]);

var ENUMS = new Map([
  ["style", new Set(["huge", "title", "body", "small", "muted", "label"])],
  ["align", new Set(["start", "center", "end", "top", "bottom", "topStart", "topEnd", "bottomStart", "bottomEnd"])],
  ["justify", new Set(["start", "center", "end", "spaceBetween", "spaceAround", "spaceEvenly"])],
  ["fit", new Set(["contain", "cover", "fill"])],
  ["font", new Set(["mono", "sans", "serif", "icon"])],
  ["fill", new Set(["width", "height"])],
  ["cap", new Set(["round", "butt", "square"])],
  ["position", new Set(["above", "below"])],
]);

var ENUM_WORDS = (function () {
  var s = new Set();
  ENUMS.forEach(function (words) {
    words.forEach(function (w) {
      s.add(w);
    });
  });
  return s;
})();

var TEXT_STYLE = new Set(["font", "fontWeight", "italic", "letterSpacing"]);

var DRAW = new Map([
  ["rect", { min: 4, max: 4, group: false }],
  ["circle", { min: 3, max: 3, group: false }],
  ["arc", { min: 5, max: 5, group: false }],
  ["line", { min: 4, max: 4, group: false }],
  ["path", { min: 1, max: 1, group: false }],
  ["text", { min: 3, max: 3, group: false }],
  ["image", { min: 5, max: 5, group: false }],
  ["translate", { min: 2, max: 2, group: true }],
  ["rotate", { min: 1, max: 3, group: true }],
  ["scale", { min: 1, max: 4, group: true }],
  ["clip", { min: 4, max: 4, group: true }],
  ["layer", { min: 1, max: 1, group: true }],
  ["sprite", { min: 4, max: 4, group: false }],
]);

var DRAW_NAMED = new Set(["fill", "stroke", "width", "cap", "radius", "closed", "size", "color", "align", "bold", "palette", "font", "fontWeight", "italic", "letterSpacing"]);

var FACE_FILE = "face \"…\" { }";
var APP_FILE = "app \"…\" { }";
var PANEL_FILE = "panel \"…\" { }";
/** A panel's read-only name for the prompt bar's text. */
var QUERY = "query";
var APP_STATUS_BAR = "an app's statusBar";
var GRADIENT_BACKGROUND = "a gradient background";
var FONT_FILE = "a font of its own";
var CANVAS_TEXT_STYLE = "text(...) with font, fontWeight, italic or letterSpacing";
var WEB_IMAGE = "an image from the web";
var FMT_TIME_ZONE = "fmtTime with a time zone or language";
var FLATTEN_DEPTH = "flatten with a depth";
var ON_FIRST = "on … first";
var HANDLER_IF = "if in a handler";
var HANDLER_LET = "let in a handler";

/** What needs a newer language than 1, with the version: using one without meta { owl: N } is an error. */
var SINCE = (function () {
  var m = new Map([["Terminal", 2], ["sprite", 3]]);
  function all(v, names) {
    for (var i = 0; i < names.length; i++) m.set(names[i], v);
  }
  all(4, ["Slider", "Input", "file", "android.notifications", "android.volume", "volume", "notification", "every", "at", "when", "on"]);
  all(5, ["screen", "close", "screenWidth", "screenHeight", "optional", "linux", "android.system"]);
  all(6, ["Input.focus", "sh", "corners"]);
  all(7, ["android.alarm", "android.modes", "torch", "share", "haptic"]);
  all(8, [APP_FILE, "android.apps", WEB_IMAGE, "sound", "enc", "post", "screenInset"]);
  all(9, ["parseTime", "fmtAgo", "fmtNum", FMT_TIME_ZONE, "random", "shuffle", "hash"]);
  all(9, ["set", "remove", "merge", "reduce", "scan", "groupBy", "toJson", "capitalize", "asin", "acos", FLATTEN_DEPTH, ON_FIRST]);
  all(9, [HANDLER_IF, HANDLER_LET]);
  all(10, [FACE_FILE, "onLongPress"]);
  all(10, ["Text.spans", "Text.fontWeight", "Text.letterSpacing", GRADIENT_BACKGROUND, "frost"]);
  all(10, ["android.agents", "android.recent", "open", "ask", "Popup", "Input.underline"]);
  all(10, [FONT_FILE, CANVAS_TEXT_STYLE]);
  // owl 11: panels, files a swipe on home opens (the app drawer is one), with the prompt bar's text; the drawer's
  // apps and what their long-press menu does; long lists built as they scroll into view; the bar's search ranking;
  // an app that hides the status bar.
  all(11, [PANEL_FILE, QUERY, "onKey", "android.drawer", "appAction", "workApps", "shortcuts", APP_STATUS_BAR]);
  all(11, ["Column.lazy", "Grid.lazy", "Column.reverse", "Grid.reverse", "Image.label", "Text.minLines", "rank", "strongMatch", "chunk"]);
  // owl 12: how much of an app's top a camera cutout covers, once it hides the status bar.
  all(12, ["screenTop"]);
  return m;
})();

/** Package managers a widget can declare in requires, with what a package name may look like. */
var MANAGERS = new Map([["pacman", /^[a-z0-9@_+][a-z0-9@._+-]*$/]]);

var HANDLER_PARAMS = new Map([
  ["onTap", ["x", "y"]],
  ["onLongPress", ["x", "y"]],
  ["onDrag", ["dx", "dy", "x", "y"]],
  ["onChange", ["value"]],
  ["onSubmit", ["value"]],
  ["onDismiss", []],
  // A panel's, at its top: a key pressed in the prompt bar while it's open.
  ["onKey", ["value"]],
]);

var HANDLER_KINDS = new Map([
  ["onChange", ["Slider", "Input"]],
  ["onSubmit", ["Input"]],
  ["onDismiss", ["Popup"]],
]);

var TRIGGER_PARAMS = new Map([["on", ["value", "old"]]]);

var ANDROID = ["battery", "device", "media", "notifications", "volume", "system", "alarm", "modes", "apps", "agents", "recent", "drawer"];

var ACTION_WORDS = new Map([
  ["media", { words: new Set(["toggle", "play", "pause", "next", "previous", "open"]), message: "media takes toggle, play, pause, next, previous, open", numbers: false }],
  ["volume", { words: new Set(["up", "down", "mute", "unmute", "toggle"]), message: "volume takes a level in percent, or up, down, mute, unmute, toggle", numbers: true }],
  ["torch", { words: new Set(["on", "off", "toggle"]), message: "torch takes true, false, on, off, toggle", numbers: false }],
  ["notification", { words: new Set(["open", "dismiss"]), message: "notification takes open, dismiss and a notification's key", numbers: false }],
  ["appAction", { words: new Set(["pin", "info", "uninstall", "remove", "edit", "share"]), message: "appAction takes pin, info, uninstall, remove, edit, share and an app's key", numbers: false }],
  ["workApps", { words: new Set(["pause", "resume", "toggle"]), message: "workApps takes pause, resume, toggle", numbers: false }],
]);

/** Handler-only calls, with how many values they take. */
var ACTIONS = new Map([
  ["terminal", [1, 2]], ["app", [1, 1]], ["run", [1, 1]], ["post", [1, 3]], ["url", [1, 1]], ["launcher", [1, 1]],
  ["refresh", [0, 1]], ["media", [1, 1]], ["androidApp", [1, 1]], ["copy", [1, 1]], ["notify", [1, 2]], ["volume", [1, 1]],
  ["notification", [2, 2]], ["screen", [0, 0]], ["close", [0, 0]], ["torch", [1, 1]], ["share", [1, 1]], ["haptic", [0, 0]],
  ["sound", [1, 1]], ["open", [1, 1]], ["ask", [1, 2]], ["appAction", [2, 2]], ["workApps", [1, 1]], ["shortcuts", [1, 1]],
]);

/** The tile's size and the screen's, readable anywhere a declaration of the same name doesn't shadow it. */
var TILE = new Set(["cols", "rows", "tileWidth", "tileHeight", "screenWidth", "screenHeight", "screenInset", "screenTop", "corners"]);

/** Builtins that always give a number (or null). */
var NUMBERS = new Set(["int", "round", "floor", "ceil", "abs", "fixed", "len", "count", "sum", "min", "max", "clamp"]);

var WIDGET_PROPS = ["size", "minSize", "page", "order", "padding", "background"];
var FACE_PROPS = ["page", "order", "padding", "background", "statusBar"];

var THEME = (function () {
  var names = [
    "accent", "background", "foreground", "muted", "surface", "border",
    "red", "green", "yellow", "blue", "magenta", "cyan", "orange", "purple", "brown", "white", "black",
    "bright_red", "bright_green", "bright_yellow", "bright_blue", "bright_magenta", "bright_cyan",
    "bright_foreground", "dark_foreground", "lighter_background", "dark_background", "selection", "cursor",
  ];
  for (var i = 0; i <= 15; i++) names.push("color" + i);
  return new Set(names);
})();

// ---------------------------------------------------------------------------------------------
// Configuration: the phone's language and time zone, and the names and zones an engine without
// Intl (QML's V4) can't provide on its own. See configure().
// ---------------------------------------------------------------------------------------------

var HAS_INTL = typeof Intl !== "undefined" && typeof Intl.DateTimeFormat === "function";

var config = {
  language: null,
  timeZone: null,
  names: null,
  zoneOffset: null,
  zoneName: null,
  numberSymbols: null,
};

var namesCache = new Map();
var symbolsCache = new Map();
var zoneCache = new Map();
var patternCache = new Map();
var systemZoneCache = null;

/**
 * Sets the language ("de", "en-US"), the time zone ("Europe/Berlin") and, for engines without Intl,
 * hooks for month and day names, zone offsets and number symbols. Each key is optional; null resets it.
 */
function configure(options) {
  var o = options || {};
  var keys = ["language", "timeZone", "names", "zoneOffset", "zoneName", "numberSymbols"];
  for (var i = 0; i < keys.length; i++) if (Object.prototype.hasOwnProperty.call(o, keys[i])) config[keys[i]] = o[keys[i]];
  namesCache = new Map();
  symbolsCache = new Map();
  zoneCache = new Map();
  systemZoneCache = null;
}

function normalizeTag(tag) {
  return String(tag).replace(/_/g, "-");
}

function defaultLanguage() {
  if (config.language) return normalizeTag(config.language);
  if (HAS_INTL) {
    try {
      return new Intl.DateTimeFormat().resolvedOptions().locale;
    } catch (e) {
      // fall through
    }
  }
  return "en";
}

function langOf(language) {
  return language === "" || language === null || language === undefined ? defaultLanguage() : normalizeTag(language);
}

// Calendar arithmetic on epoch days, for any year (Howard Hinnant's algorithms).

function daysFromCivil(y, m, d) {
  y -= m <= 2 ? 1 : 0;
  var era = Math.floor(y / 400);
  var yoe = y - era * 400;
  var doy = Math.floor((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5) + d - 1;
  var doe = yoe * 365 + Math.floor(yoe / 4) - Math.floor(yoe / 100) + doy;
  return era * 146097 + doe - 719468;
}

function civilFromDays(z) {
  z += 719468;
  var era = Math.floor(z / 146097);
  var doe = z - era * 146097;
  var yoe = Math.floor((doe - Math.floor(doe / 1460) + Math.floor(doe / 36524) - Math.floor(doe / 146096)) / 365);
  var y = yoe + era * 400;
  var doy = doe - (365 * yoe + Math.floor(yoe / 4) - Math.floor(yoe / 100));
  var mp = Math.floor((5 * doy + 2) / 153);
  var d = doy - Math.floor((153 * mp + 2) / 5) + 1;
  var m = mp + (mp < 10 ? 3 : -9);
  return [y + (m <= 2 ? 1 : 0), m, d];
}

function isLeap(y) {
  return (y % 4 === 0 && y % 100 !== 0) || y % 400 === 0;
}

function monthLength(y, m) {
  if (m === 2) return isLeap(y) ? 29 : 28;
  return m === 4 || m === 6 || m === 9 || m === 11 ? 30 : 31;
}

function floorMod(a, b) {
  return ((a % b) + b) % b;
}

// Time zones: a fixed offset, a region resolved through Intl or the zoneOffset hook, or the system's.

function Zone(id, kind, fixed) {
  this.id = id;
  this.kind = kind; // "fixed" | "region" | "local"
  this.fixed = fixed;
}

var MAX_DATE_MS = 8.64e15;

var intlZoneFormats = new Map();

function intlOffset(id, ms) {
  var f = intlZoneFormats.get(id);
  if (!f) {
    f = new Intl.DateTimeFormat("en-US", {
      timeZone: id, hourCycle: "h23", era: "short", year: "numeric", month: "numeric", day: "numeric",
      hour: "numeric", minute: "numeric", second: "numeric",
    });
    intlZoneFormats.set(id, f);
  }
  var t = Math.max(-MAX_DATE_MS, Math.min(MAX_DATE_MS, ms));
  var parts = f.formatToParts(new Date(t));
  var y = 1970, mo = 1, d = 1, h = 0, mi = 0, s = 0, bc = false;
  for (var i = 0; i < parts.length; i++) {
    var p = parts[i];
    var v = parseInt(p.value, 10);
    if (p.type === "year") y = v;
    else if (p.type === "month") mo = v;
    else if (p.type === "day") d = v;
    else if (p.type === "hour") h = v === 24 ? 0 : v;
    else if (p.type === "minute") mi = v;
    else if (p.type === "second") s = v;
    else if (p.type === "era") bc = /^B/i.test(p.value);
  }
  if (bc) y = 1 - y;
  var local = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
  return local - Math.floor(t / 1000);
}

/** Seconds east of UTC at [ms]. */
Zone.prototype.offsetAt = function (ms) {
  if (this.kind === "fixed") return this.fixed;
  if (this.kind === "region") {
    if (config.zoneOffset) {
      var o = config.zoneOffset(this.id, ms / 1000);
      if (typeof o === "number" && isFinite(o)) return o;
    }
    if (HAS_INTL) {
      try {
        return intlOffset(this.id, ms);
      } catch (e) {
        // fall through to the system's
      }
    }
  }
  var t = Math.max(-MAX_DATE_MS, Math.min(MAX_DATE_MS, ms));
  var off = -new Date(t).getTimezoneOffset() * 60;
  return off === 0 ? 0 : off;
};

/** Java's ZoneOffset.of: Z, +h, +hh, +hh:mm, +hhmm, +hh:mm:ss, +hhmmss within ±18:00. Null when it isn't one. */
function parseOffset(s) {
  if (s === "Z") return 0;
  var m = /^([+-])(\d{1,2})(?::?(\d{2})(?::?(\d{2}))?)?$/.exec(s);
  if (!m) return null;
  var body = s.substring(1);
  // +hh:mm and +hhmm, not +hh:mm00 or mixed separators.
  if (m[3] !== undefined && /^\d{2}:\d{2}\d{2}$|^\d{4}:\d{2}$/.test(body)) return null;
  if (m[2].length === 1 && m[3] !== undefined) return null;
  var h = parseInt(m[2], 10);
  var mi = m[3] !== undefined ? parseInt(m[3], 10) : 0;
  var se = m[4] !== undefined ? parseInt(m[4], 10) : 0;
  if (h > 18 || mi > 59 || se > 59) return null;
  var total = h * 3600 + mi * 60 + se;
  if (total > 18 * 3600) return null;
  return m[1] === "-" ? (total === 0 ? 0 : -total) : total;
}

function offsetId(total) {
  if (total === 0) return "Z";
  var a = Math.abs(total);
  var h = Math.floor(a / 3600);
  var mi = Math.floor(a / 60) % 60;
  var s = a % 60;
  return (total < 0 ? "-" : "+") + pad2(h) + ":" + pad2(mi) + (s ? ":" + pad2(s) : "");
}

function pad2(n) {
  return n < 10 ? "0" + n : String(n);
}

function regionKnown(id) {
  if (config.zoneOffset) {
    var o = config.zoneOffset(id, 0);
    if (typeof o === "number" && isFinite(o)) return true;
    if (!HAS_INTL) return false;
  }
  if (HAS_INTL) {
    try {
      new Intl.DateTimeFormat("en-US", { timeZone: id });
      return true;
    } catch (e) {
      return false;
    }
  }
  return null; // can't tell
}

/** Java's ZoneId.of. Throws for what isn't a zone. */
function parseZoneId(id) {
  var cached = zoneCache.get(id);
  if (cached) return cached;
  var z;
  if (id === "Z" || startsWith(id, "+") || startsWith(id, "-")) {
    var o = parseOffset(id);
    if (o === null) throw new Error("Invalid ID for ZoneOffset: " + id);
    z = new Zone(offsetId(o), "fixed", o);
  } else if (id === "UTC" || id === "GMT" || id === "UT") {
    z = new Zone(id, "fixed", 0);
  } else if (/^(UTC|GMT|UT)[+-]/.test(id)) {
    var pre = /^(UTC|GMT|UT)/.exec(id)[1];
    var o2 = parseOffset(id.substring(pre.length));
    if (o2 === null) throw new Error("Invalid ID for offset-based ZoneId: " + id);
    z = new Zone(o2 === 0 ? pre : pre + offsetId(o2), "fixed", o2);
  } else {
    if (!/^[A-Za-z][A-Za-z0-9~\/._+-]+$/.test(id)) throw new Error("Invalid ID for region-based ZoneId: " + id);
    var known = regionKnown(id);
    if (known === false) throw new Error("Unknown time-zone ID: " + id);
    // Without Intl or configure({zoneOffset}) a named zone can't be checked, and reads as the system's.
    z = new Zone(id, "region", 0);
  }
  zoneCache.set(id, z);
  return z;
}

/** The phone's zone: configure({timeZone}), else the engine's own. */
function systemZone() {
  if (systemZoneCache) return systemZoneCache;
  var z = null;
  if (config.timeZone) {
    try {
      z = parseZoneId(String(config.timeZone));
    } catch (e) {
      z = null;
    }
  }
  if (!z && HAS_INTL) {
    try {
      var id = new Intl.DateTimeFormat().resolvedOptions().timeZone;
      if (id) z = new Zone(id, "region", 0);
    } catch (e) {
      z = null;
    }
  }
  if (!z) z = new Zone(null, "local", 0);
  systemZoneCache = z;
  return z;
}

function zoneIdText(z, ms) {
  if (z.id !== null) return z.id;
  return offsetId(z.offsetAt(ms));
}

/** A time zone by name or offset; null or "" is the phone's. */
function zoneArg(v) {
  if (v === null || toStr(v) === "") return systemZone();
  try {
    return parseZoneId(toStr(v));
  } catch (e) {
    throw new WidgetError("unknown time zone '" + toStr(v) + "'; use a name like \"Europe/Berlin\" or an offset like \"+02:00\"");
  }
}

/** The calendar fields of [ms] in [zone]. */
function zonedFields(ms, zone) {
  var off = zone.offsetAt(ms);
  var localMs = ms + off * 1000;
  var days = Math.floor(localMs / 86400000);
  var msOfDay = localMs - days * 86400000;
  var c = civilFromDays(days);
  return {
    year: c[0],
    month: c[1],
    day: c[2],
    hour: Math.floor(msOfDay / 3600000),
    minute: Math.floor(msOfDay / 60000) % 60,
    second: Math.floor(msOfDay / 1000) % 60,
    nano: (msOfDay % 1000) * 1000000,
    msOfDay: msOfDay,
    epochDay: days,
    dow: floorMod(days + 3, 7) + 1,
    doy: days - daysFromCivil(c[0], 1, 1) + 1,
    offset: off,
    zone: zone,
    ms: ms,
  };
}

/** Epoch seconds of a local date-time in [zone], as ZonedDateTime.of: a gap moves it later, an overlap takes the earlier offset. */
function localToEpoch(zone, y, mo, d, h, mi, s) {
  var local = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
  if (zone.kind === "fixed") return local - zone.fixed;
  var a = zone.offsetAt((local - 172800) * 1000);
  var b = zone.offsetAt((local + 172800) * 1000);
  var cands = a === b ? [a] : [Math.max(a, b), Math.min(a, b)];
  for (var i = 0; i < cands.length; i++) {
    if (zone.offsetAt((local - cands[i]) * 1000) === cands[i]) return local - cands[i];
  }
  var guess = zone.offsetAt(local * 1000);
  if (zone.offsetAt((local - guess) * 1000) === guess) return local - guess;
  return local - a;
}

// Names of months, days, eras and day periods: the configure({names}) hook, Intl, or English.

var EN = {
  months: {
    full: ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"],
    short: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"],
    narrow: ["J", "F", "M", "A", "M", "J", "J", "A", "S", "O", "N", "D"],
  },
  days: {
    full: ["Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"],
    short: ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"],
    narrow: ["M", "T", "W", "T", "F", "S", "S"],
  },
  ampm: ["AM", "PM"],
  eras: { full: ["Before Christ", "Anno Domini"], short: ["BC", "AD"], narrow: ["B", "A"] },
};

function intlPart(lang, opts, date, type) {
  var parts = new Intl.DateTimeFormat(lang, opts).formatToParts(date);
  for (var i = 0; i < parts.length; i++) if (parts[i].type === type) return parts[i].value;
  return null;
}

function names(lang) {
  var cached = namesCache.get(lang);
  if (cached) return cached;
  var hook = config.names;
  var styles = ["full", "short", "narrow"];
  var intlStyle = { full: "long", short: "short", narrow: "narrow" };
  var out = { months: {}, monthsStandalone: {}, days: {}, daysStandalone: {}, ampm: EN.ampm.slice(), eras: {} };
  var useIntl = HAS_INTL;
  if (useIntl) {
    try {
      new Intl.DateTimeFormat(lang);
    } catch (e) {
      useIntl = false;
    }
  }
  for (var si = 0; si < styles.length; si++) {
    var st = styles[si];
    var mf = [], ms = [], df = [], ds = [];
    for (var m = 1; m <= 12; m++) {
      var date = new Date(Date.UTC(2021, m - 1, 15, 12));
      var f = null, s = null;
      if (hook && hook.month) {
        f = hook.month(m, st, false, lang);
        s = hook.month(m, st, true, lang);
      }
      if (useIntl) {
        if (f === null || f === undefined) f = intlPart(lang, { month: intlStyle[st], day: "numeric", timeZone: "UTC" }, date, "month");
        if (s === null || s === undefined) s = intlPart(lang, { month: intlStyle[st], timeZone: "UTC" }, date, "month");
      }
      mf.push(f === null || f === undefined ? EN.months[st][m - 1] : String(f));
      ms.push(s === null || s === undefined ? mf[m - 1] : String(s));
    }
    for (var d = 1; d <= 7; d++) {
      // 2024-01-01 was a Monday.
      var dd = new Date(Date.UTC(2024, 0, d, 12));
      var g = null, h = null;
      if (hook && hook.day) {
        g = hook.day(d, st, false, lang);
        h = hook.day(d, st, true, lang);
      }
      if (useIntl) {
        if (g === null || g === undefined) g = intlPart(lang, { weekday: intlStyle[st], day: "numeric", timeZone: "UTC" }, dd, "weekday");
        if (h === null || h === undefined) h = intlPart(lang, { weekday: intlStyle[st], timeZone: "UTC" }, dd, "weekday");
      }
      df.push(g === null || g === undefined ? EN.days[st][d - 1] : String(g));
      ds.push(h === null || h === undefined ? df[d - 1] : String(h));
    }
    out.months[st] = mf;
    out.monthsStandalone[st] = ms;
    out.days[st] = df;
    out.daysStandalone[st] = ds;
    var eras = EN.eras[st].slice();
    if (useIntl) {
      try {
        var bc = intlPart(lang, { era: intlStyle[st], year: "numeric", timeZone: "UTC" }, new Date(Date.UTC(-100, 0, 1)), "era");
        var ad = intlPart(lang, { era: intlStyle[st], year: "numeric", timeZone: "UTC" }, new Date(Date.UTC(2000, 0, 1)), "era");
        if (bc) eras[0] = bc;
        if (ad) eras[1] = ad;
      } catch (e) {
        // English
      }
    }
    out.eras[st] = eras;
  }
  var am = null, pm = null;
  if (hook && hook.ampm) {
    am = hook.ampm(false, lang);
    pm = hook.ampm(true, lang);
  }
  if (useIntl) {
    if (am === null || am === undefined) am = intlPart(lang, { hour: "numeric", hour12: true, timeZone: "UTC" }, new Date(Date.UTC(2021, 0, 1, 3)), "dayPeriod");
    if (pm === null || pm === undefined) pm = intlPart(lang, { hour: "numeric", hour12: true, timeZone: "UTC" }, new Date(Date.UTC(2021, 0, 1, 15)), "dayPeriod");
  }
  if (am !== null && am !== undefined) out.ampm[0] = String(am);
  if (pm !== null && pm !== undefined) out.ampm[1] = String(pm);
  namesCache.set(lang, out);
  return out;
}

/** Number symbols for fmtNum: the configure({numberSymbols}) hook, Intl, or plain ASCII. */
function numberSymbols(lang) {
  var cached = symbolsCache.get(lang);
  if (cached) return cached;
  var out = { decimal: ".", group: ",", zero: "0" };
  var hook = config.numberSymbols ? config.numberSymbols(lang) : null;
  if (hook) {
    if (hook.decimal) out.decimal = String(hook.decimal);
    if (hook.group !== undefined && hook.group !== null) out.group = String(hook.group);
    if (hook.zero) out.zero = String(hook.zero);
  } else if (HAS_INTL && typeof Intl.NumberFormat === "function") {
    try {
      var nf = new Intl.NumberFormat(lang);
      var parts = nf.formatToParts(1234567.5);
      for (var i = 0; i < parts.length; i++) {
        if (parts[i].type === "group") out.group = parts[i].value;
        else if (parts[i].type === "decimal") out.decimal = parts[i].value;
      }
      out.zero = nf.format(0);
    } catch (e) {
      // ASCII
    }
  }
  symbolsCache.set(lang, out);
  return out;
}

/** The week rules java.time's WeekFields.of(locale) has: the first day (1 Monday ... 7 Sunday) and the minimal days. */
var SUNDAY_REGIONS = new Set(["US", "CA", "MX", "BR", "JP", "KR", "TW", "HK", "IL", "PH", "IN", "ZA", "SA", "AR", "CO", "PE", "VE", "GT", "HN", "SV", "NI", "PA", "DO", "PR", "BZ", "TH", "ID", "KE", "MO", "CN"]);
var ISO_REGIONS = new Set(["AD", "AT", "AX", "BE", "BG", "CH", "CZ", "DE", "DK", "EE", "ES", "FI", "FJ", "FO", "FR", "GB", "GF", "GG", "GI", "GP", "GR", "HU", "IE", "IM", "IS", "IT", "JE", "LI", "LT", "LU", "MC", "MQ", "NL", "NO", "PL", "PT", "RE", "RU", "SE", "SJ", "SK", "SM", "VA"]);
var LANG_REGION = { en: "US", de: "DE", fr: "FR", it: "IT", es: "ES", nl: "NL", sv: "SE", nb: "NO", no: "NO", da: "DK", fi: "FI", pl: "PL", cs: "CZ", pt: "BR", ru: "RU", ja: "JP", ko: "KR", zh: "CN", he: "IL", ar: "EG", hu: "HU", el: "GR", sk: "SK", bg: "BG", et: "EE", lt: "LT", is: "IS" };

function weekDef(lang) {
  var m = /^([A-Za-z]{2,3})(?:-[A-Za-z]{4})?(?:-([A-Za-z]{2}|\d{3}))?/.exec(lang);
  var language = m ? m[1].toLowerCase() : "en";
  var region = m && m[2] ? m[2].toUpperCase() : LANG_REGION[language] || "";
  if (SUNDAY_REGIONS.has(region)) return { first: 7, minDays: 1 };
  return { first: 1, minDays: ISO_REGIONS.has(region) ? 4 : 1 };
}

function localizedDow(F, wd) {
  return floorMod(F.dow - wd.first, 7) + 1;
}

function startOfWeekOffset(day, dow, wd) {
  var weekStart = floorMod(day - dow, 7);
  var offset = -weekStart;
  if (weekStart + 1 > wd.minDays) offset = 7 - weekStart;
  return offset;
}

function computeWeek(offset, day) {
  return Math.floor((7 + offset + (day - 1)) / 7);
}

function yearLength(y) {
  return isLeap(y) ? 366 : 365;
}

function weekOfWeekBasedYear(F, wd) {
  var dow = localizedDow(F, wd);
  var offset = startOfWeekOffset(F.doy, dow, wd);
  var week = computeWeek(offset, F.doy);
  if (week === 0) {
    // The last week of the year before.
    var prev = civilFromDays(F.epochDay - F.doy);
    var G = { dow: floorMod(F.epochDay - F.doy + 3, 7) + 1, doy: yearLength(prev[0]), epochDay: F.epochDay - F.doy, year: prev[0] };
    return weekOfWeekBasedYear(G, wd);
  }
  if (week > 50) {
    var newYearWeek = computeWeek(offset, yearLength(F.year) + wd.minDays);
    if (week >= newYearWeek) week = week - newYearWeek + 1;
  }
  return week;
}

function weekBasedYear(F, wd) {
  var dow = localizedDow(F, wd);
  var offset = startOfWeekOffset(F.doy, dow, wd);
  var week = computeWeek(offset, F.doy);
  if (week === 0) return F.year - 1;
  var newYearWeek = computeWeek(offset, yearLength(F.year) + wd.minDays);
  if (week >= newYearWeek) return F.year + 1;
  return F.year;
}

function weekOfMonth(F, wd) {
  var dow = localizedDow(F, wd);
  var offset = startOfWeekOffset(F.day, dow, wd);
  return computeWeek(offset, F.day);
}

// java.time patterns: compiled once into elements that format and parse.

var OFFSET_PATTERNS = ["+HH", "+HHmm", "+HH:mm", "+HHMM", "+HH:MM", "+HHMMss", "+HH:MM:ss", "+HHMMSS", "+HH:MM:SS"];

function textStyleOf(count, letter) {
  if (count <= 3) return "short";
  if (count === 4) return "full";
  if (count === 5) return "narrow";
  throw new Error("Too many pattern letters: " + letter);
}

function numEl(field, min, max, sign) {
  return { t: "num", field: field, min: min, max: max, sign: sign };
}

function valueEl(field, count, letter, maxCount) {
  if (count === 1) return numEl(field, 1, 19, "NORMAL");
  if (count === 2 || (maxCount && count <= maxCount)) return numEl(field, count, count, "NOT_NEGATIVE");
  throw new Error("Too many pattern letters: " + letter);
}

function patternField(c, count) {
  switch (c) {
    case "G":
      return { t: "text", field: "era", style: textStyleOf(count, c) };
    case "E":
      return { t: "text", field: "dow", style: textStyleOf(count, c), standalone: false };
    case "a":
      if (count !== 1) throw new Error("Too many pattern letters: a");
      return { t: "text", field: "ampm", style: "short" };
    case "B":
      if (count === 1) return { t: "text", field: "period", style: "short" };
      if (count === 4) return { t: "text", field: "period", style: "full" };
      if (count === 5) return { t: "text", field: "period", style: "narrow" };
      throw new Error("Wrong number of pattern letters: B");
    case "e":
    case "c":
      if (count === 1 || (c === "e" && count === 2)) return numEl("ldow", count, count, "NOT_NEGATIVE");
      if (count === 2) throw new Error("Invalid pattern \"cc\"");
      return { t: "text", field: "dow", style: textStyleOf(count, c), standalone: c === "c" };
    case "M":
    case "L":
    case "Q":
    case "q":
      var field = c === "M" || c === "L" ? "month" : "quarter";
      if (count === 1) return numEl(field, 1, 19, "NORMAL");
      if (count === 2) return numEl(field, 2, 2, "NOT_NEGATIVE");
      if (count > 5) throw new Error("Too many pattern letters: " + c);
      return { t: "text", field: field, style: textStyleOf(count, c), standalone: c === "L" || c === "q" };
    case "y":
    case "u":
    case "Y":
      var yf = c === "y" ? "yoe" : c === "u" ? "year" : "wbyear";
      if (count === 2) return { t: "reduced", field: yf };
      if (count < 4) return numEl(yf, count, 19, "NORMAL");
      return numEl(yf, count, 19, "EXCEEDS_PAD");
    case "w":
      if (count > 2) throw new Error("Too many pattern letters: w");
      return numEl("week", count, count === 1 ? 19 : 2, count === 1 ? "NORMAL" : "NOT_NEGATIVE");
    case "W":
      if (count > 1) throw new Error("Too many pattern letters: W");
      return numEl("weekOfMonth", 1, 19, "NORMAL");
    case "d":
      return valueEl("day", count, c);
    case "h":
      return valueEl("clockHourAmPm", count, c);
    case "H":
      return valueEl("hour", count, c);
    case "k":
      return valueEl("clockHourDay", count, c);
    case "K":
      return valueEl("hourAmPm", count, c);
    case "m":
      return valueEl("minute", count, c);
    case "s":
      return valueEl("second", count, c);
    case "D":
      if (count === 1) return numEl("doy", 1, 19, "NORMAL");
      if (count <= 3) return numEl("doy", count, 3, "NOT_NEGATIVE");
      throw new Error("Too many pattern letters: D");
    case "g":
      return numEl("mjd", count, 19, "NORMAL");
    case "S":
      if (count > 9) throw new Error("Maximum width must be from 1 to 9 inclusive but was " + count);
      return { t: "frac", width: count };
    case "F":
      if (count > 1) throw new Error("Too many pattern letters: F");
      return numEl("alignedWeekOfMonth", 1, 19, "NORMAL");
    case "A":
      return count === 1 ? numEl("milliOfDay", 1, 19, "NORMAL") : numEl("milliOfDay", count, count, "NOT_NEGATIVE");
    case "n":
      return count === 1 ? numEl("nano", 1, 19, "NORMAL") : numEl("nano", count, count, "NOT_NEGATIVE");
    case "N":
      return count === 1 ? numEl("nanoOfDay", 1, 19, "NORMAL") : numEl("nanoOfDay", count, count, "NOT_NEGATIVE");
    case "V":
      if (count !== 2) throw new Error("Pattern letter count must be 2: V");
      return { t: "zoneid" };
    case "v":
      if (count === 1) return { t: "zonename", style: "short", generic: true };
      if (count === 4) return { t: "zonename", style: "full", generic: true };
      throw new Error("Wrong number of pattern letters: v");
    case "z":
      if (count > 4) throw new Error("Too many pattern letters: z");
      return { t: "zonename", style: count === 4 ? "full" : "short", generic: false };
    case "O":
      if (count === 1) return { t: "locoffset", full: false };
      if (count === 4) return { t: "locoffset", full: true };
      throw new Error("Pattern letter count must be 1 or 4: O");
    case "X":
      if (count > 5) throw new Error("Too many pattern letters: X");
      return { t: "offset", pattern: OFFSET_PATTERNS[count + (count === 1 ? 0 : 1)], zero: "Z" };
    case "x":
      if (count > 5) throw new Error("Too many pattern letters: x");
      return { t: "offset", pattern: OFFSET_PATTERNS[count + (count === 1 ? 0 : 1)], zero: count === 1 ? "+00" : count % 2 === 0 ? "+0000" : "+00:00" };
    case "Z":
      if (count < 4) return { t: "offset", pattern: "+HHMM", zero: "+0000" };
      if (count === 4) return { t: "locoffset", full: true };
      if (count === 5) return { t: "offset", pattern: "+HH:MM:ss", zero: "Z" };
      throw new Error("Too many pattern letters: Z");
  }
  throw new Error("Unknown pattern letter: " + c);
}

function isPatternLetter(c) {
  return (c >= "A" && c <= "Z") || (c >= "a" && c <= "z");
}

/** DateTimeFormatterBuilder.appendPattern: elements, or an Error for a pattern java.time refuses. */
function compileTimePattern(p) {
  var cached = patternCache.get(p);
  if (cached) return cached;
  var root = [];
  var stack = [root];
  var cur = root;
  var i = 0;
  while (i < p.length) {
    var c = p.charAt(i);
    if (isPatternLetter(c)) {
      var j = i + 1;
      while (j < p.length && p.charAt(j) === c) j++;
      var count = j - i;
      var padWidth = 0;
      if (c === "p") {
        if (j < p.length && isPatternLetter(p.charAt(j))) {
          padWidth = count;
          c = p.charAt(j);
          i = j;
          j = i + 1;
          while (j < p.length && p.charAt(j) === c) j++;
          count = j - i;
        } else {
          throw new Error("Pad letter 'p' must be followed by valid pad pattern: " + p);
        }
      }
      var el = patternField(c, count);
      cur.push(padWidth > 0 ? { t: "pad", width: padWidth, el: el } : el);
      i = j;
    } else if (c === "'") {
      var k = i + 1;
      for (; k < p.length; k++) {
        if (p.charAt(k) === "'") {
          if (k + 1 < p.length && p.charAt(k + 1) === "'") k++;
          else break;
        }
      }
      if (k >= p.length) throw new Error("Pattern ends with an incomplete string literal: " + p);
      var str = p.substring(i + 1, k);
      cur.push({ t: "lit", s: str === "" ? "'" : replaceAllText(str, "''", "'") });
      i = k + 1;
    } else if (c === "[") {
      var opt = { t: "opt", items: [] };
      cur.push(opt);
      stack.push(opt.items);
      cur = opt.items;
      i++;
    } else if (c === "]") {
      if (stack.length === 1) throw new Error("Pattern invalid as it contains ] without previous [");
      stack.pop();
      cur = stack[stack.length - 1];
      i++;
    } else if (c === "{" || c === "}" || c === "#") {
      throw new Error("Pattern includes reserved character: '" + c + "'");
    } else {
      cur.push({ t: "lit", s: c });
      i++;
    }
  }
  patternCache.set(p, root);
  return root;
}

function fieldValue(F, field, lang) {
  switch (field) {
    case "year":
      return F.year;
    case "yoe":
      return F.year >= 1 ? F.year : 1 - F.year;
    case "wbyear":
      return weekBasedYear(F, weekDef(lang));
    case "month":
      return F.month;
    case "quarter":
      return Math.floor((F.month - 1) / 3) + 1;
    case "day":
      return F.day;
    case "doy":
      return F.doy;
    case "hour":
      return F.hour;
    case "clockHourAmPm":
      return F.hour % 12 === 0 ? 12 : F.hour % 12;
    case "hourAmPm":
      return F.hour % 12;
    case "clockHourDay":
      return F.hour === 0 ? 24 : F.hour;
    case "minute":
      return F.minute;
    case "second":
      return F.second;
    case "nano":
      return F.nano;
    case "milliOfDay":
      return F.msOfDay;
    case "nanoOfDay":
      return F.msOfDay * 1000000;
    case "mjd":
      return F.epochDay + 40587;
    case "week":
      return weekOfWeekBasedYear(F, weekDef(lang));
    case "weekOfMonth":
      return weekOfMonth(F, weekDef(lang));
    case "alignedWeekOfMonth":
      return Math.floor((F.day - 1) / 7) + 1;
    case "ldow":
      return localizedDow(F, weekDef(lang));
  }
  throw new Error("Unsupported field: " + field);
}

function zeroPad(s, w) {
  while (s.length < w) s = "0" + s;
  return s;
}

function formatNumber(el, v) {
  var neg = v < 0;
  var digits = String(Math.abs(v));
  if (digits.length > el.max) throw new Error("Field cannot be printed as the value " + v + " exceeds the maximum print width of " + el.max);
  digits = zeroPad(digits, el.min);
  if (neg) {
    if (el.sign === "NOT_NEGATIVE") throw new Error("Field cannot be printed as the value " + v + " cannot be negative");
    return "-" + digits;
  }
  if (el.sign === "EXCEEDS_PAD" && el.min < 19 && v >= Math.pow(10, el.min)) return "+" + digits;
  return digits;
}

var QUARTERS = { short: ["Q1", "Q2", "Q3", "Q4"], full: ["1st quarter", "2nd quarter", "3rd quarter", "4th quarter"], narrow: ["1", "2", "3", "4"] };

function dayPeriod(hour, minute, style) {
  if (hour === 0 && minute === 0) return "midnight";
  if (hour === 12 && minute === 0) return "noon";
  var long = style === "full";
  if (hour >= 6 && hour < 12) return long ? "in the morning" : "in the morning";
  if (hour >= 12 && hour < 18) return "in the afternoon";
  if (hour >= 18 && hour < 21) return "in the evening";
  return "at night";
}

function zoneNameText(F, style, generic, lang) {
  var z = F.zone;
  if (z.kind === "fixed") {
    if (z.id === "UTC" || z.id === "GMT" || z.id === "UT") {
      if (style === "full") return z.id === "UTC" ? "Coordinated Universal Time" : z.id === "GMT" ? "Greenwich Mean Time" : "Universal Time";
      return z.id;
    }
    return z.id;
  }
  var id = zoneIdText(z, F.ms);
  if (config.zoneName) {
    var n = config.zoneName(id, F.ms / 1000, generic ? (style === "full" ? "genericLong" : "genericShort") : style === "full" ? "long" : "short", lang);
    if (n !== null && n !== undefined) return String(n);
  }
  if (HAS_INTL && z.kind === "region") {
    var opt = generic ? (style === "full" ? "longGeneric" : "shortGeneric") : style === "full" ? "long" : "short";
    try {
      var name = intlPart(lang, { timeZone: z.id, timeZoneName: opt }, new Date(Math.max(-MAX_DATE_MS, Math.min(MAX_DATE_MS, F.ms))), "timeZoneName");
      if (name) return name;
    } catch (e) {
      // the offset below
    }
  }
  return locOffset(F.offset, style === "full");
}

function locOffset(total, full) {
  if (total === 0) return "GMT";
  var a = Math.abs(total);
  var h = Math.floor(a / 3600);
  var mi = Math.floor(a / 60) % 60;
  var s = a % 60;
  var sign = total < 0 ? "-" : "+";
  if (full) return "GMT" + sign + pad2(h) + ":" + pad2(mi) + (s ? ":" + pad2(s) : "");
  return "GMT" + sign + h + (mi || s ? ":" + pad2(mi) : "") + (s ? ":" + pad2(s) : "");
}

function offsetText(total, pattern, zero) {
  if (total === 0) return zero;
  var a = Math.abs(total);
  var h = Math.floor(a / 3600);
  var mi = Math.floor(a / 60) % 60;
  var s = a % 60;
  var colon = pattern.indexOf(":") >= 0;
  var out = (total < 0 ? "-" : "+") + pad2(h);
  var body = pattern.substring(3); // after +HH
  var sep = colon ? ":" : "";
  if (body === "") return out;
  // minutes: "mm" optional, "MM" always
  var minAlways = body.indexOf("MM") >= 0;
  var secAlways = body.indexOf("SS") >= 0;
  var secOptional = body.indexOf("ss") >= 0;
  var minOptional = !minAlways && body.indexOf("mm") >= 0;
  if (minAlways || (minOptional && (mi > 0 || s > 0))) {
    out += sep + pad2(mi);
    if (secAlways || (secOptional && s > 0)) out += sep + pad2(s);
  }
  return out;
}

function formatElements(els, F, lang) {
  var out = "";
  for (var i = 0; i < els.length; i++) out += formatElement(els[i], F, lang);
  return out;
}

function formatElement(el, F, lang) {
  switch (el.t) {
    case "lit":
      return el.s;
    case "opt":
      return formatElements(el.items, F, lang);
    case "pad":
      var s = formatElement(el.el, F, lang);
      if (s.length > el.width) throw new Error("Cannot print as output of " + s.length + " characters exceeds pad width of " + el.width);
      while (s.length < el.width) s = " " + s;
      return s;
    case "num":
      return formatNumber(el, fieldValue(F, el.field, lang));
    case "reduced":
      return zeroPad(String(floorMod(fieldValue(F, el.field, lang), 100)), 2);
    case "frac":
      return zeroPad(String(F.nano), 9).substring(0, el.width);
    case "text":
      var N = names(lang);
      switch (el.field) {
        case "month":
          return (el.standalone ? N.monthsStandalone : N.months)[el.style][F.month - 1];
        case "dow":
          return (el.standalone ? N.daysStandalone : N.days)[el.style][F.dow - 1];
        case "era":
          return N.eras[el.style][F.year >= 1 ? 1 : 0];
        case "ampm":
          return N.ampm[F.hour < 12 ? 0 : 1];
        case "quarter":
          return QUARTERS[el.style][Math.floor((F.month - 1) / 3)];
        case "period":
          return dayPeriod(F.hour, F.minute, el.style);
      }
      break;
    case "zoneid":
      return zoneIdText(F.zone, F.ms);
    case "zonename":
      return zoneNameText(F, el.style, el.generic, lang);
    case "locoffset":
      return locOffset(F.offset, el.full);
    case "offset":
      return offsetText(F.offset, el.pattern, el.zero);
  }
  throw new Error("bad element");
}

/** fmtTime(seconds, pattern, zone, language). */
function fmtTime(seconds, pattern, zone, language) {
  var ms = toLong(seconds * 1000);
  try {
    var els = compileTimePattern(pattern);
    return formatElements(els, zonedFields(ms, zone), langOf(language));
  } catch (e) {
    throw new WidgetError("bad time pattern '" + pattern + "'");
  }
}

// Parsing with a pattern: English names, case-insensitive, as omalauncher's parseTime.

function matchText(text, pos, candidates) {
  // Longest first, so "May" doesn't stop "Mayday"-like prefixes.
  var best = -1;
  var bestLen = -1;
  var lower = text.toLowerCase();
  for (var i = 0; i < candidates.length; i++) {
    var c = candidates[i].toLowerCase();
    if (c.length > bestLen && lower.substr(pos, c.length) === c) {
      best = i;
      bestLen = c.length;
    }
  }
  return best < 0 ? null : [best, bestLen];
}

function adjacentWidth(els, from) {
  // Fixed-width numbers right after a variable one (HHmm after d): their digits are left for them.
  var w = 0;
  for (var j = from; j < els.length; j++) {
    var e = els[j];
    if (e.t === "num" && e.min === e.max) w += e.min;
    else if (e.t === "reduced") w += 2;
    else if (e.t === "frac") w += e.width;
    else break;
  }
  return w;
}

function parseNumberAt(text, pos, min, max) {
  var j = pos;
  while (j < text.length && j - pos < max && text.charAt(j) >= "0" && text.charAt(j) <= "9") j++;
  if (j - pos < min) return null;
  return [parseInt(text.substring(pos, j), 10), j];
}

function parseOffsetText(text, pos, pattern, zero) {
  if (zero.length > 0 && text.substr(pos, zero.length).toLowerCase() === zero.toLowerCase()) {
    // "+00:00" as no offset still reads; "Z" matched here.
    return [0, pos + zero.length];
  }
  var sign = text.charAt(pos);
  if (sign !== "+" && sign !== "-") return null;
  var colon = pattern.indexOf(":") >= 0;
  var body = pattern.substring(3);
  var j = pos + 1;
  var hh = parseNumberAt(text, j, 2, 2);
  if (!hh) return null;
  j = hh[1];
  var mi = 0;
  var s = 0;
  var minAlways = body.indexOf("MM") >= 0;
  var minOptional = !minAlways && body.indexOf("mm") >= 0;
  var secAlways = body.indexOf("SS") >= 0;
  var secOptional = body.indexOf("ss") >= 0;
  if (minAlways || minOptional) {
    var k = j;
    if (colon) {
      if (text.charAt(k) === ":") k++;
      else if (minAlways) return null;
      else k = -1;
    }
    var mm = k >= 0 ? parseNumberAt(text, k, 2, 2) : null;
    if (mm) {
      mi = mm[0];
      j = mm[1];
      if (secAlways || secOptional) {
        var k2 = j;
        if (colon) {
          if (text.charAt(k2) === ":") k2++;
          else if (secAlways) return null;
          else k2 = -1;
        }
        var ss = k2 >= 0 ? parseNumberAt(text, k2, 2, 2) : null;
        if (ss) {
          s = ss[0];
          j = ss[1];
        } else if (secAlways) return null;
      }
    } else if (minAlways) return null;
  }
  if (hh[0] > 18 || mi > 59 || s > 59) return null;
  var total = hh[0] * 3600 + mi * 60 + s;
  return [sign === "-" ? -total : total, j];
}

var ZONE_ABBREVIATIONS = { UTC: 0, UT: 0, GMT: 0, Z: 0, EST: -18000, EDT: -14400, CST: -21600, CDT: -18000, MST: -25200, MDT: -21600, PST: -28800, PDT: -25200 };

function parseElements(els, text, pos, st) {
  for (var i = 0; i < els.length; i++) {
    var el = els[i];
    var r = parseElement(el, els, i, text, pos, st);
    if (r < 0) return -1;
    pos = r;
  }
  return pos;
}

function parseElement(el, els, i, text, pos, st) {
  var r;
  switch (el.t) {
    case "lit":
      if (text.substr(pos, el.s.length).toLowerCase() !== el.s.toLowerCase()) return -1;
      return pos + el.s.length;
    case "opt":
      var saved = Object.assign({}, st.f);
      var p = parseElements(el.items, text, pos, st);
      if (p < 0) {
        st.f = saved;
        return pos;
      }
      return p;
    case "pad":
      var start = pos;
      while (pos < text.length && text.charAt(pos) === " " && pos - start < el.width) pos++;
      return parseElement(el.el, els, i, text, pos, st);
    case "num":
      var max = el.max;
      if (el.min !== el.max) {
        var reserve = adjacentWidth(els, i + 1);
        if (reserve > 0) {
          var avail = 0;
          while (pos + avail < text.length && text.charAt(pos + avail) >= "0" && text.charAt(pos + avail) <= "9") avail++;
          max = Math.min(max, Math.max(el.min, avail - reserve));
        }
      }
      var neg = false;
      if ((el.sign === "NORMAL" || el.sign === "EXCEEDS_PAD") && (text.charAt(pos) === "-" || (el.sign === "EXCEEDS_PAD" && text.charAt(pos) === "+"))) {
        neg = text.charAt(pos) === "-";
        pos++;
      }
      r = parseNumberAt(text, pos, el.min, max);
      if (!r) return -1;
      st.f[el.field] = neg ? -r[0] : r[0];
      return r[1];
    case "reduced":
      r = parseNumberAt(text, pos, 2, 2);
      if (!r) return -1;
      st.f[el.field] = 2000 + r[0];
      return r[1];
    case "frac":
      r = parseNumberAt(text, pos, el.width, el.width);
      if (!r) return -1;
      st.f.nano = parseInt(zeroPad(text.substring(pos, r[1]), 0) + "000000000".substring(el.width), 10);
      return r[1];
    case "text":
      var list;
      if (el.field === "month") list = EN.months[el.style];
      else if (el.field === "dow") list = EN.days[el.style];
      else if (el.field === "era") list = EN.eras[el.style];
      else if (el.field === "ampm") list = EN.ampm;
      else if (el.field === "quarter") list = QUARTERS[el.style];
      else return -1;
      var m = matchText(text, pos, list);
      if (!m) return -1;
      st.f[el.field] = el.field === "era" || el.field === "ampm" ? m[0] : m[0] + 1;
      return pos + m[1];
    case "offset":
      r = parseOffsetText(text, pos, el.pattern, el.zero);
      if (!r) return -1;
      st.f.offset = r[0];
      return r[1];
    case "locoffset":
      if (text.substr(pos, 3).toUpperCase() !== "GMT") return -1;
      pos += 3;
      var sg = text.charAt(pos);
      if (sg !== "+" && sg !== "-") {
        st.f.offset = 0;
        return pos;
      }
      var mm = /^([+-])(\d{1,2})(?::(\d{2}))?(?::(\d{2}))?/.exec(text.substring(pos));
      if (!mm) return -1;
      var tot = parseInt(mm[2], 10) * 3600 + (mm[3] ? parseInt(mm[3], 10) * 60 : 0) + (mm[4] ? parseInt(mm[4], 10) : 0);
      st.f.offset = mm[1] === "-" ? -tot : tot;
      return pos + mm[0].length;
    case "zoneid":
    case "zonename":
      var idm = /^[A-Za-z0-9~\/._+:-]+/.exec(text.substring(pos));
      if (!idm) return -1;
      var word = idm[0];
      if (el.t === "zonename" && Object.prototype.hasOwnProperty.call(ZONE_ABBREVIATIONS, word.toUpperCase())) {
        st.f.offset = ZONE_ABBREVIATIONS[word.toUpperCase()];
        return pos + word.length;
      }
      try {
        st.f.zone = parseZoneId(word);
      } catch (e) {
        return -1;
      }
      return pos + word.length;
  }
  return -1;
}

/** java.time's SMART resolution of what a pattern read, into epoch seconds; null when it isn't a date. */
function resolveParsed(f, zone, nowSeconds) {
  var year = null;
  if (f.year !== undefined) year = f.year;
  else if (f.yoe !== undefined) year = f.era === 0 ? 1 - f.yoe : f.yoe;
  var month = f.month !== undefined ? f.month : null;
  var day = f.day !== undefined ? f.day : null;
  if (month !== null && (month < 1 || month > 12)) return null;
  if (day !== null && (day < 1 || day > 31)) return null;
  var z = f.zone || (f.offset !== undefined ? new Zone(offsetId(f.offset), "fixed", f.offset) : zone);
  var today = zonedFields(toLong(nowSeconds * 1000), zone);
  var y, m, d;
  if (year !== null && month !== null && day !== null) {
    y = year;
    m = month;
    d = Math.min(day, monthLength(y, m));
  } else if (year !== null && f.doy !== undefined) {
    if (f.doy < 1 || f.doy > yearLength(year)) return null;
    var c = civilFromDays(daysFromCivil(year, 1, 1) + f.doy - 1);
    y = c[0];
    m = c[1];
    d = c[2];
  } else if (month !== null && day !== null) {
    y = today.year;
    m = month;
    if (day > monthLength(y, m)) return null;
    d = day;
  } else {
    y = today.year;
    m = today.month;
    d = today.day;
  }
  // java.time checks a parsed day of the week against a whole date only.
  if (f.dow !== undefined && year !== null && month !== null && day !== null) {
    var dow = floorMod(daysFromCivil(y, m, d) + 3, 7) + 1;
    if (dow !== f.dow) return null;
  }
  var hour = null;
  if (f.hour !== undefined) hour = f.hour;
  else if (f.clockHourDay !== undefined) hour = f.clockHourDay === 24 ? 0 : f.clockHourDay;
  else if (f.clockHourAmPm !== undefined || f.hourAmPm !== undefined) {
    var hap = f.clockHourAmPm !== undefined ? (f.clockHourAmPm === 12 ? 0 : f.clockHourAmPm) : f.hourAmPm;
    if (hap > 11) return null;
    hour = (f.ampm === 1 ? 12 : 0) + hap;
  } else if (f.milliOfDay !== undefined) {
    hour = Math.floor(f.milliOfDay / 3600000);
  }
  var minute = 0, second = 0, nano = 0;
  if (hour !== null) {
    if (f.milliOfDay !== undefined && f.hour === undefined) {
      minute = Math.floor(f.milliOfDay / 60000) % 60;
      second = Math.floor(f.milliOfDay / 1000) % 60;
      nano = (f.milliOfDay % 1000) * 1000000;
    } else {
      minute = f.minute !== undefined ? f.minute : 0;
      second = f.second !== undefined ? f.second : 0;
      nano = f.nano !== undefined ? f.nano : 0;
    }
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return null;
  } else {
    hour = 0;
  }
  return localToEpoch(z, y, m, d, hour, minute, second) + nano / 1e9;
}

var ISO_TIME = /^(\d{4})-(\d{2})-(\d{2})(?:[Tt ](\d{2}):(\d{2})(?::(\d{2})(?:[.,](\d{1,9}))?)?)? ?([Zz]|[+-]\d{2}(?::?\d{2})?)?$/;
var BASIC_TIME = /^(\d{4})(\d{2})(\d{2})(?:[Tt](\d{2})(\d{2})(\d{2})?)?([Zz])?$/;
var RFC_1123 = /^(?:([A-Za-z]{3}), )?(\d{1,2}) ([A-Za-z]{3}) (\d{4}) (\d{1,2}):(\d{2})(?::(\d{2}))? (GMT|[+-]\d{4})$/i;
var RFC822_ZONES = { UT: "+0000", UTC: "+0000", Z: "+0000", EST: "-0500", EDT: "-0400", CST: "-0600", CDT: "-0500", MST: "-0700", MDT: "-0600", PST: "-0800", PDT: "-0700" };

function validLocal(y, m, d, h, mi, s) {
  return m >= 1 && m <= 12 && d >= 1 && d <= monthLength(y, m) && h <= 23 && mi <= 59 && s <= 59;
}

/**
 * Unix seconds for a date in text: ISO 8601, iCalendar's basic form or RFC 1123, or what a java.time
 * [pattern] describes, in English. Null when it isn't one.
 */
function parseTime(textIn, pattern, zone, nowSeconds) {
  var s = ktTrim(textIn);
  if (pattern !== "") {
    var els;
    try {
      els = compileTimePattern(pattern);
    } catch (e) {
      throw new WidgetError("bad time pattern '" + pattern + "'");
    }
    var st = { f: {} };
    var end = parseElements(els, s, 0, st);
    if (end < 0 || end !== s.length) return null;
    return resolveParsed(st.f, zone, nowSeconds);
  }
  var iso = ISO_TIME.exec(s);
  var m = iso || BASIC_TIME.exec(s);
  if (m) {
    function part(i) {
      return m[i] === undefined || m[i] === "" ? 0 : parseInt(m[i], 10);
    }
    var nanos = iso && m[7] !== undefined ? parseInt((m[7] + "000000000").substring(0, 9), 10) : 0;
    var off = m[m.length - 1];
    off = off === undefined ? "" : off.toUpperCase();
    var y = part(1), mo = part(2), d = part(3), h = part(4), mi = part(5), se = part(6);
    if (!validLocal(y, mo, d, h, mi, se)) return null;
    var z = zone;
    if (off !== "") {
      var o = parseOffset(off);
      if (o === null) return null;
      z = new Zone(offsetId(o), "fixed", o);
    }
    return localToEpoch(z, y, mo, d, h, mi, se) + nanos / 1e9;
  }
  var named = s.substring(s.lastIndexOf(" ") + 1);
  var rfc = Object.prototype.hasOwnProperty.call(RFC822_ZONES, named.toUpperCase()) ? s.substring(0, s.length - named.length) + RFC822_ZONES[named.toUpperCase()] : s;
  var r = RFC_1123.exec(rfc);
  if (!r) return null;
  var month = matchText(r[3], 0, EN.months.short);
  if (!month || month[1] !== 3) return null;
  var yy = parseInt(r[4], 10), mm = month[0] + 1, dd = parseInt(r[2], 10);
  var hh = parseInt(r[5], 10), mn = parseInt(r[6], 10), ss = r[7] ? parseInt(r[7], 10) : 0;
  if (!validLocal(yy, mm, dd, hh, mn, ss)) return null;
  if (r[1]) {
    var dw = matchText(r[1], 0, EN.days.short);
    if (!dw || dw[1] !== 3) return null;
    if (dw[0] + 1 !== floorMod(daysFromCivil(yy, mm, dd) + 3, 7) + 1) return null;
  }
  var offs = r[8].toUpperCase() === "GMT" ? 0 : parseOffset(r[8]);
  if (offs === null) return null;
  return daysFromCivil(yy, mm, dd) * 86400 + hh * 3600 + mn * 60 + ss - offs;
}

/** How long ago [seconds] were, short: now, 5m, 3h, 2d, 6w, 1y; a time still to come is "in 5m". */
function fmtAgo(seconds) {
  var s = Math.abs(seconds);
  var short;
  if (s < 60) return "now";
  if (s < 3600) short = toLong(s / 60) + "m";
  else if (s < 86400) short = toLong(s / 3600) + "h";
  else if (s < 7 * 86400) short = toLong(s / 86400) + "d";
  else if (s < 365 * 86400) short = toLong(s / (7 * 86400)) + "w";
  else short = toLong(s / (365 * 86400)) + "y";
  return seconds < 0 ? "in " + short : short;
}

/** Java's "%,.Nf" / "%.Nf" in a language: grouped thousands, the language's point and digits. */
function localizeFixed(fixed, grouping, sym) {
  var neg = startsWith(fixed, "-");
  var body = neg ? fixed.substring(1) : fixed;
  var dot = body.indexOf(".");
  var intPart = dot < 0 ? body : body.substring(0, dot);
  var frac = dot < 0 ? null : body.substring(dot + 1);
  if (grouping && intPart.length > 3 && /^\d+$/.test(intPart)) {
    var groups = [];
    var end = intPart.length;
    while (end > 3) {
      groups.unshift(intPart.substring(end - 3, end));
      end -= 3;
    }
    groups.unshift(intPart.substring(0, end));
    intPart = groups.join(sym.group);
  }
  var out = intPart + (frac !== null ? sym.decimal + frac : "");
  if (sym.zero !== "0" && sym.zero.length === 1) {
    var z = sym.zero.charCodeAt(0);
    out = out.replace(/[0-9]/g, function (c) {
      return String.fromCharCode(z + c.charCodeAt(0) - 48);
    });
  }
  return (neg ? "-" : "") + out;
}

var COMPACT_UNITS = ["", "k", "M", "B", "T"];

/** [x] in the phone's language, grouped, with [digits] after the point; compact divides into k, M, B and T. */
function fmtNum(x, digits, compact, sign) {
  if (x !== x || x === Infinity || x === -Infinity) return numStr(x);
  var sym = numberSymbols(defaultLanguage());
  function digitsFor(v) {
    return digits !== null ? coerceIn(digits, 0, 10) : compact && Math.abs(v) < 10 ? 1 : 0;
  }
  function shown(v, d) {
    return Math.round(Math.abs(v) * Math.pow(10, d)) / Math.pow(10, d);
  }
  var v = x;
  var unit = 0;
  var d = digitsFor(v);
  // 999.97 shows as 1000 at one digit: that's 1k.
  while (compact && unit < COMPACT_UNITS.length - 1 && shown(v, d) >= 1000) {
    v /= 1000;
    unit++;
    d = digitsFor(v);
  }
  // No "-0" for a number that rounds to zero.
  if (Math.abs(v) < 0.5 / Math.pow(10, d)) v = 0;
  var s = localizeFixed(javaFixed(v, d), !compact, sym);
  if (compact && digits === null && d > 0) {
    var zero = sym.zero.length === 1 ? sym.zero : "0";
    while (s.length > 0 && s.charAt(s.length - 1) === zero) s = s.substring(0, s.length - 1);
    while (s.length > 0 && endsWith(s, sym.decimal)) s = s.substring(0, s.length - sym.decimal.length);
  }
  return (sign && v > 0 ? "+" : "") + s + COMPACT_UNITS[unit];
}

// ---------------------------------------------------------------------------------------------
// Built-in functions
// ---------------------------------------------------------------------------------------------

/** Lists built by widgets are capped; commands can print a lot. */
var MAX_LIST = 1000;

function capped(items) {
  return items.length > MAX_LIST ? items.slice(0, MAX_LIST) : items;
}

/** A map's entries as {key, value} maps. */
function entriesOf(o) {
  var out = [];
  o.m.forEach(function (v, k) {
    out.push(omap(["key", k, "value", v]));
  });
  return out;
}

/** What for and list properties walk: a list's items, a map's {key, value} entries, at most MAX_LIST; nothing for anything else. */
function iterable(v) {
  if (Array.isArray(v)) return capped(v);
  if (v instanceof OMap) return capped(entriesOf(v));
  return [];
}

/** The arguments of a call, read the ways built-ins need them. */
function Args(args, host) {
  this.args = args;
  this.host = host;
  this.size = args.length;
}

Args.prototype.get = function (i) {
  var v = this.args[i];
  return v === undefined ? null : v;
};

Args.prototype.num = function (i, def) {
  if (def !== undefined && i >= this.args.length) return def;
  var v = this.get(i);
  if (typeof v === "number") return v;
  var n = num(v);
  return n === null ? (def !== undefined ? def : 0) : n;
};

Args.prototype.int = function (i, def) {
  if (i >= this.args.length) return def;
  var n = num(this.get(i));
  return n === null ? def : toInt(n);
};

Args.prototype.str = function (i) {
  var v = this.get(i);
  return v === null ? "" : toStr(v);
};

Args.prototype.list = function (i) {
  var v = this.get(i);
  if (Array.isArray(v)) return v;
  if (v instanceof OMap) return Array.from(v.m.values());
  if (v === null) return [];
  return [v];
};

Args.prototype.fn = function (i) {
  var v = this.get(i);
  if (!(v instanceof Fn)) throw new WidgetError("argument " + (i + 1) + " must be a function like x => x.name");
  return v;
};

Args.prototype.tick = function (n) {
  if (this.host && this.host.budget) this.host.budget.tick(n);
};

function Builtin(min, max, impl, pure) {
  this.min = min;
  this.max = max;
  this.impl = impl;
  this.pure = pure !== false;
}

/** Null in, null out: formatting a value that hasn't loaded yet shows "…", not "0". */
function strict(b) {
  var impl = b.impl;
  return new Builtin(b.min, b.max, function (a) {
    return a.get(0) === null ? null : impl(a);
  }, b.pure);
}

function math(f) {
  return strict(new Builtin(1, 1, function (a) {
    return f(a.num(0));
  }));
}

/** Numeric text compares as numbers: command output is always text. */
function compareValues(a, b) {
  var x = num(a);
  var y = num(b);
  if (x !== null && y !== null) return dcompare(x, y);
  return strcmp(toStr(a), toStr(b));
}

function withAlpha(argb, alpha) {
  if (alpha >= 1) return argb;
  var a = toInt(Math.fround(((argb >>> 24) & 0xff) * alpha));
  return ((a << 24) | (argb & 0xffffff)) | 0;
}

/** ARGB of any color-like value: theme names, #hex strings, colors. */
function argbOf(v, host) {
  if (v instanceof Col) {
    var t = v.theme !== null && host ? host.theme(v.theme) : null;
    return withAlpha(t === null || t === undefined ? v.argb : t, v.alpha);
  }
  if (typeof v === "string") {
    if (startsWith(v, "#")) return parseHex(v);
    var th = host ? host.theme(v) : null;
    return th === undefined ? null : th;
  }
  return null;
}

function colorOf(v) {
  if (v instanceof Col) return v;
  if (typeof v === "string") {
    if (startsWith(v, "#")) {
      var h = parseHex(v);
      return h === null ? null : new Col(null, h);
    }
    return THEME.has(v) ? new Col(v, GRAY) : null;
  }
  return null;
}

function rgbCol(r, g, b, a) {
  function c(x) {
    return toInt(coerceIn(x, 0, 255) + 0.5);
  }
  return new Col(null, (c(a * 255) << 24) | (c(r) << 16) | (c(g) << 8) | c(b));
}

function hslCol(h, s, l, a) {
  var hh = (((h % 360) + 360) % 360) / 60;
  var c = (1 - Math.abs(2 * l - 1)) * s;
  var x = c * (1 - Math.abs((hh % 2) - 1));
  var rgb;
  switch (toInt(hh)) {
    case 0:
      rgb = [c, x, 0];
      break;
    case 1:
      rgb = [x, c, 0];
      break;
    case 2:
      rgb = [0, c, x];
      break;
    case 3:
      rgb = [0, x, c];
      break;
    case 4:
      rgb = [x, 0, c];
      break;
    default:
      rgb = [c, 0, x];
  }
  var m = l - c / 2;
  return rgbCol((rgb[0] + m) * 255, (rgb[1] + m) * 255, (rgb[2] + m) * 255, a);
}

function gradientOf(radial, a, coords) {
  var colors = [];
  var list = a.list(coords);
  for (var i = 0; i < list.length; i++) {
    var c = colorOf(list[i]);
    if (c !== null) colors.push(c);
  }
  if (colors.length < 2) throw new WidgetError("a gradient needs at least two colors");
  var cs = [];
  for (var j = 0; j < coords; j++) cs.push(Math.fround(a.num(j)));
  return new Gradient(radial, cs, colors);
}

var regexCache = new Map();

/** A Java regex as a JavaScript one: (?i), (?m) and (?s) at its start become flags. */
function regexOf(p) {
  var r = regexCache.get(p);
  if (r) return r;
  var flags = "";
  var src = p;
  var m = /^\(\?([imsux]+)\)/.exec(src);
  if (m) {
    src = src.substring(m[0].length);
    if (m[1].indexOf("i") >= 0) flags += "i";
    if (m[1].indexOf("m") >= 0) flags += "m";
    if (m[1].indexOf("s") >= 0) src = src.replace(/(^|[^\\])\./g, "$1[\\s\\S]");
  }
  // Java's \p{Alpha}-style POSIX classes that JavaScript lacks.
  src = src.replace(/\\p\{Alpha\}/g, "[A-Za-z]").replace(/\\p\{Digit\}/g, "[0-9]").replace(/\\p\{Alnum\}/g, "[A-Za-z0-9]")
    .replace(/\\p\{Upper\}/g, "[A-Z]").replace(/\\p\{Lower\}/g, "[a-z]").replace(/\\p\{Punct\}/g, "[!-\\/:-@\\[-`{-~]")
    .replace(/\\p\{Space\}/g, "[ \\t\\n\\x0B\\f\\r]").replace(/\\Z/g, "$").replace(/\\A/g, "^").replace(/\\z/g, "$");
  try {
    r = new RegExp(src, flags);
  } catch (e) {
    if (UNI) {
      try {
        r = new RegExp(src, flags + "u");
      } catch (e2) {
        throw new Error(errorMessage(e));
      }
    } else {
      throw new Error(errorMessage(e));
    }
  }
  if (regexCache.size > 256) regexCache.clear();
  regexCache.set(p, r);
  return r;
}

function matchResult(m) {
  if (m.length > 1) {
    var groups = [];
    for (var i = 1; i < m.length; i++) groups.push(m[i] === undefined ? "" : m[i]);
    return groups;
  }
  return m[0];
}

/** FNV-1a over the text of [values], mixed (murmur3's finish), in [0, 1): the same numbers as omalauncher's. */
function hashValues(values) {
  var h = 0x811c9dc5 | 0;
  for (var i = 0; i < values.length; i++) {
    if (i > 0) h = Math.imul(h, 0x01000193);
    var s = toStr(values[i]);
    for (var j = 0; j < s.length; j++) h = Math.imul(h ^ s.charCodeAt(j), 0x01000193);
  }
  h = h ^ (h >>> 16);
  h = Math.imul(h, 0x85ebca6b | 0);
  h = h ^ (h >>> 13);
  h = Math.imul(h, 0xc2b2ae35 | 0);
  h = h ^ (h >>> 16);
  return (h >>> 0) / 4294967296;
}

/** mulberry32, seeded from [seed]'s hash: the same seed shuffles the same way. */
function seeded(seed) {
  var state = toLong(hashValues([seed]) * 4294967296) | 0;
  return function () {
    state = (state + 0x6d2b79f5) | 0;
    var t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t = t ^ ((t + Math.imul(t ^ (t >>> 7), t | 61)) | 0);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/** Fisher-Yates; [next] gives numbers in [0, 1). */
function shuffled(items, next) {
  var out = items.slice();
  for (var i = out.length - 1; i >= 1; i--) {
    var j = toInt(next() * (i + 1));
    var t = out[i];
    out[i] = out[j];
    out[j] = t;
  }
  return out;
}

function flattenList(items, depth) {
  if (depth <= 0) return items;
  var out = [];
  for (var i = 0; i < items.length; i++) {
    if (Array.isArray(items[i])) {
      var inner = flattenList(items[i], depth - 1);
      for (var j = 0; j < inner.length; j++) out.push(inner[j]);
    } else {
      out.push(items[i]);
    }
  }
  return out;
}

/** [v] with [key] set to [to] (or removed, for undefined): a list by index, from the end when negative, or a map by name. */
function edited(v, key, to) {
  if (Array.isArray(v)) {
    var n = num(key);
    var i = n === null ? null : toInt(n);
    if (i !== null && i < 0) i = v.length + i;
    if (i === null || i < 0 || i >= v.length) return v;
    if (to === undefined) {
      return v.filter(function (x, j) {
        return j !== i;
      });
    }
    var copy = v.slice();
    copy[i] = to;
    return copy;
  }
  if (v instanceof OMap) {
    var m = new Map(v.m);
    if (to === undefined) m.delete(toStr(key));
    else m.set(toStr(key), to);
    return new OMap(m);
  }
  if (v === null) return to === undefined ? null : omap([toStr(key), to]);
  return v;
}

/** Omarchy's weather glyphs (Nerd Font nf-weather, drawn with font: icon) for a wttr.in weatherCode. */
function weatherIcon(code, night) {
  switch (code) {
    case 113:
      return night ? "" : "";
    case 116:
      return night ? "" : "";
    case 143: case 248: case 260:
      return night ? "" : "";
    case 176: case 263: case 353:
      return night ? "" : "";
    case 179: case 227: case 230: case 323: case 326: case 368:
      return night ? "" : "";
    case 182: case 185: case 281: case 284: case 311: case 314: case 317: case 320: case 350: case 362: case 365: case 374: case 377:
      return "";
    case 200: case 386: case 389: case 392: case 395:
      return "";
    case 266: case 293: case 296: case 299: case 302: case 305: case 308: case 356: case 359:
      return "";
    case 329: case 332: case 335: case 338: case 371:
      return "";
  }
  return "";
}

/**
 * From 2^52 up a double has no fraction left to round, and Kotlin's roundToLong would stop at
 * Long's maximum. NaN, also from 0 scaled by an infinite 10^digits, stays NaN.
 */
function roundTo(x, digits) {
  var p = Math.pow(10, digits);
  var v = x * p;
  if (v !== v) return NaN;
  if (Math.abs(v) >= 4503599627370496) return x;
  return Math.round(v) / p + 0;
}

function toRadians(x) {
  return x * 0.017453292519943295;
}

function toDegrees(x) {
  return x * 57.29577951308232;
}

function nowOf(host) {
  if (host && typeof host.nowSeconds === "function") return host.nowSeconds();
  return Date.now() / 1000;
}

function randomOf(host) {
  if (host && typeof host.random === "function") return host.random();
  return Math.random();
}

function textOrEmpty(v) {
  return v === null ? "" : text(v);
}

var BUILTINS = new Map();

function def(name, b) {
  BUILTINS.set(name, b);
}

// numbers
def("min", new Builtin(1, 16, function (a) {
  if (a.size === 1) {
    var l = a.list(0);
    var out = null;
    for (var i = 0; i < l.length; i++) {
      var n = num(l[i]);
      if (n !== null) out = out === null ? n : Math.min(out, n);
    }
    return out;
  }
  var r = null;
  for (var j = 0; j < a.size; j++) {
    var v = num(a.args[j]);
    if (v === null) v = Number.MAX_VALUE;
    r = r === null ? v : Math.min(r, v);
  }
  return r;
}));
def("max", new Builtin(1, 16, function (a) {
  if (a.size === 1) {
    var l = a.list(0);
    var out = null;
    for (var i = 0; i < l.length; i++) {
      var n = num(l[i]);
      if (n !== null) out = out === null ? n : Math.max(out, n);
    }
    return out;
  }
  var r = null;
  for (var j = 0; j < a.size; j++) {
    var v = num(a.args[j]);
    if (v === null) v = -Number.MAX_VALUE;
    r = r === null ? v : Math.max(r, v);
  }
  return r;
}));
def("clamp", new Builtin(3, 3, function (a) {
  var lo = a.num(1);
  var hi = a.num(2);
  return coerceIn(a.num(0), lo, hi < lo ? lo : hi);
}));
def("lerp", new Builtin(3, 3, function (a) {
  return a.num(0) + (a.num(1) - a.num(0)) * a.num(2);
}));
def("round", strict(new Builtin(1, 2, function (a) {
  var r = roundTo(a.num(0), a.int(1, 0));
  if (r !== r) throw new Error("Cannot round NaN value.");
  return r;
})));
def("floor", math(Math.floor));
def("ceil", math(Math.ceil));
def("abs", math(Math.abs));
def("sqrt", math(Math.sqrt));
def("sin", math(Math.sin));
def("cos", math(Math.cos));
def("tan", math(Math.tan));
def("rad", math(toRadians));
def("deg", math(toDegrees));
def("sign", math(Math.sign));
def("asin", math(Math.asin));
def("acos", math(Math.acos));
def("pow", strict(new Builtin(2, 2, function (a) {
  return Math.pow(a.num(0), a.num(1));
})));
def("atan2", new Builtin(2, 2, function (a) {
  return Math.atan2(a.num(0), a.num(1));
}));
def("num", new Builtin(1, 2, function (a) {
  var n = num(a.get(0));
  return n !== null ? n : a.size > 1 ? a.get(1) : null;
}));
def("int", strict(new Builtin(1, 1, function (a) {
  var n = num(a.get(0));
  return n === null ? null : toLong(n);
})));

// text
def("str", new Builtin(1, 1, function (a) {
  return a.str(0);
}));
def("len", new Builtin(1, 1, function (a) {
  var v = a.get(0);
  if (Array.isArray(v)) return v.length;
  if (v instanceof OMap) return v.m.size;
  if (typeof v === "string") return v.length;
  return 0;
}));
def("trim", new Builtin(1, 1, function (a) {
  return ktTrim(a.str(0));
}));
def("upper", new Builtin(1, 1, function (a) {
  return a.str(0).toUpperCase();
}));
def("capitalize", strict(new Builtin(1, 1, function (a) {
  var s = a.str(0);
  return s.length === 0 ? s : s.charAt(0).toUpperCase() + s.substring(1);
})));
def("lower", new Builtin(1, 1, function (a) {
  return a.str(0).toLowerCase();
}));
def("lines", new Builtin(1, 1, function (a) {
  return capped(ktLines(a.str(0)).filter(function (l) {
    return !isBlank(l);
  }));
}));
def("words", new Builtin(1, 1, function (a) {
  return capped(ktTrim(a.str(0)).split(/[ \t\n\u000B\f\r]+/).filter(function (w) {
    return w.length > 0;
  }));
}));
def("split", new Builtin(2, 2, function (a) {
  var s = a.str(0);
  var sep = a.str(1);
  if (sep === "") {
    var out = [""];
    for (var i = 0; i < s.length; i++) out.push(s.charAt(i));
    out.push("");
    return capped(out);
  }
  return capped(s.split(sep));
}));
def("join", new Builtin(1, 2, function (a) {
  var sep = a.size > 1 ? a.str(1) : "";
  return a.list(0).map(toStr).join(sep);
}));
def("replace", new Builtin(3, 3, function (a) {
  return replaceAllText(a.str(0), a.str(1), a.str(2));
}));
def("sh", new Builtin(1, 1, function (a) {
  return shQuote(textOrEmpty(a.get(0)));
}));
def("enc", new Builtin(1, 1, function (a) {
  return urlEncode(textOrEmpty(a.get(0)));
}));
def("startsWith", new Builtin(2, 2, function (a) {
  return startsWith(a.str(0), a.str(1));
}));
def("endsWith", new Builtin(2, 2, function (a) {
  return endsWith(a.str(0), a.str(1));
}));
def("contains", new Builtin(2, 2, function (a) {
  var v = a.get(0);
  if (Array.isArray(v)) return indexOfValue(v, a.get(1)) >= 0;
  if (v instanceof OMap) return v.m.has(a.str(1));
  return a.str(0).indexOf(a.str(1)) >= 0;
}));
def("sub", new Builtin(2, 3, function (a) {
  var s = a.str(0);
  var from = a.int(1, 0);
  if (from < 0) from = s.length + from;
  from = coerceIn(from, 0, s.length);
  var to = a.int(2, s.length);
  if (to < 0) to = s.length + to;
  to = coerceIn(to, from, s.length);
  return s.substring(from, to);
}));
def("pad", strict(new Builtin(2, 3, function (a) {
  // Capped: a width like a timestamp would allocate gigabytes.
  var w = coerceIn(a.int(1, 0), -MAX_LIST, MAX_LIST);
  var cs = a.str(2);
  var c = cs.length > 0 ? cs.charAt(0) : " ";
  var s = a.str(0);
  var fill = "";
  for (var i = s.length; i < Math.abs(w); i++) fill += c;
  return w >= 0 ? fill + s : s + fill;
})));
def("fixed", strict(new Builtin(2, 2, function (a) {
  return javaFixed(a.num(0), coerceIn(a.int(1, 0), 0, 10));
})));
def("fmtBytes", strict(new Builtin(1, 1, function (a) {
  var v = a.num(0);
  var unit = 0;
  var units = ["B", "K", "M", "G", "T", "P"];
  while (Math.abs(v) >= 1024 && unit < units.length - 1) {
    v /= 1024;
    unit++;
  }
  return unit === 0 ? toLong(v) + "B" : javaFixed(v, v < 10 ? 1 : 0) + units[unit];
})));
def("fmtDuration", strict(new Builtin(1, 1, function (a) {
  var s = Math.max(toLong(a.num(0)), 0);
  var d = Math.floor(s / 86400);
  var h = Math.floor((s % 86400) / 3600);
  var m = Math.floor((s % 3600) / 60);
  if (d > 0) return d + "d " + h + "h";
  if (h > 0) return h + "h " + m + "m";
  if (m > 0) return m + "m " + (s % 60) + "s";
  return s + "s";
})));
def("fmtTime", strict(new Builtin(2, 4, function (a) {
  return fmtTime(a.num(0), a.str(1), zoneArg(a.get(2)), a.str(3));
})));
def("parseTime", strict(new Builtin(1, 3, function (a) {
  return parseTime(a.str(0), a.str(1), zoneArg(a.get(2)), nowOf(a.host));
}, false)));
def("fmtAgo", strict(new Builtin(2, 2, function (a) {
  if (a.get(1) === null) return null;
  return fmtAgo(a.num(1) - a.num(0));
})));
def("fmtNum", strict(new Builtin(1, 2, function (a) {
  var o = a.get(1);
  if (o instanceof OMap) {
    var dg = o.has("digits") ? num(o.get("digits")) : null;
    return fmtNum(a.num(0), dg === null ? null : toInt(dg), o.has("compact") && truthy(o.get("compact")), o.has("sign") && truthy(o.get("sign")));
  }
  if (o === null) return fmtNum(a.num(0), null, false, false);
  var n = num(o);
  if (n === null) throw new WidgetError("fmtNum takes a number of digits or a map like {compact: true}");
  return fmtNum(a.num(0), toInt(n), false, false);
}, false)));
def("weatherIcon", new Builtin(1, 2, function (a) {
  return weatherIcon(a.int(0, 0), truthy(a.get(1)));
}));
def("match", new Builtin(2, 2, function (a) {
  var r = regexOf(a.str(1));
  r.lastIndex = 0;
  var m = r.exec(a.str(0));
  return m ? matchResult(m) : null;
}));
def("matchAll", new Builtin(2, 2, function (a) {
  var base = regexOf(a.str(1));
  var r = new RegExp(base.source, "g" + (base.ignoreCase ? "i" : "") + (base.multiline ? "m" : "") + (base.unicode ? "u" : ""));
  var s = a.str(0);
  var out = [];
  var m;
  while (out.length < MAX_LIST && (m = r.exec(s)) !== null) {
    out.push(matchResult(m));
    if (m[0].length === 0) r.lastIndex++;
    if (r.lastIndex > s.length) break;
  }
  return out;
}));
def("parseJson", new Builtin(1, 1, function (a) {
  return Json.parseOrText(a.str(0));
}));

// lists
def("range", new Builtin(1, 3, function (a) {
  var from = a.size === 1 ? 0 : a.num(0);
  var to = a.size === 1 ? a.num(0) : a.num(1);
  var step = a.num(2, 1);
  if (step === 0) step = 1;
  var out = [];
  var x = from;
  while (((step > 0 && x < to) || (step < 0 && x > to)) && out.length < MAX_LIST) {
    out.push(x);
    x += step;
  }
  return out;
}));
def("map", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length);
  var out = [];
  for (var i = 0; i < l.length; i++) out.push(f.call([l[i], i]));
  return capped(out);
}));
def("filter", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length);
  var out = [];
  for (var i = 0; i < l.length; i++) if (truthy(f.call([l[i], i]))) out.push(l[i]);
  return capped(out);
}));
def("find", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  for (var i = 0; i < l.length; i++) if (truthy(f.call([l[i]]))) return l[i];
  return null;
}));
def("any", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  for (var i = 0; i < l.length; i++) if (truthy(f.call([l[i]]))) return true;
  return false;
}));
def("all", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  for (var i = 0; i < l.length; i++) if (!truthy(f.call([l[i]]))) return false;
  return true;
}));
def("count", new Builtin(1, 2, function (a) {
  if (a.size > 1) {
    var f = a.fn(1);
    var l = a.list(0);
    var n = 0;
    for (var i = 0; i < l.length; i++) if (truthy(f.call([l[i]]))) n++;
    return n;
  }
  return a.list(0).length;
}));
def("sum", new Builtin(1, 2, function (a) {
  var l = a.list(0);
  var f = a.size > 1 ? a.fn(1) : null;
  var s = 0;
  for (var i = 0; i < l.length; i++) {
    var n = num(f ? f.call([l[i]]) : l[i]);
    s += n === null ? 0 : n;
  }
  return s;
}));
def("avg", new Builtin(1, 2, function (a) {
  var l = a.list(0);
  var f = a.size > 1 ? a.fn(1) : null;
  if (l.length === 0) return null;
  var s = 0;
  for (var i = 0; i < l.length; i++) {
    var n = num(f ? f.call([l[i]]) : l[i]);
    s += n === null ? 0 : n;
  }
  return s / l.length;
}));
def("sort", new Builtin(1, 1, function (a) {
  return capped(stableSort(a.list(0), compareValues));
}));
def("sortBy", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length * 4);
  var keyed = l.map(function (v) {
    return [v, f.call([v])];
  });
  return capped(stableSort(keyed, function (x, y) {
    return compareValues(x[1], y[1]);
  }).map(function (p) {
    return p[0];
  }));
}));
def("reverse", new Builtin(1, 1, function (a) {
  return capped(a.list(0).slice().reverse());
}));
def("take", new Builtin(2, 2, function (a) {
  var k = Math.max(a.int(1, 0), 0);
  if (typeof a.get(0) === "string") return a.str(0).substring(0, k);
  return capped(a.list(0).slice(0, k));
}));
def("drop", new Builtin(2, 2, function (a) {
  var k = Math.max(a.int(1, 0), 0);
  if (typeof a.get(0) === "string") return a.str(0).substring(Math.min(k, a.str(0).length));
  return capped(a.list(0).slice(k));
}));
def("first", new Builtin(1, 1, function (a) {
  var l = a.list(0);
  return l.length > 0 ? l[0] : null;
}));
def("last", new Builtin(1, 1, function (a) {
  var l = a.list(0);
  return l.length > 0 ? l[l.length - 1] : null;
}));
def("indexOf", new Builtin(2, 2, function (a) {
  return indexOfValue(a.list(0), a.get(1));
}));
// ---------------------------------------------------------------------------------------------
// The bar's ranking (omalauncher's AppSearch), for rank() and strongMatch(): what's typed is either an app to
// open or a prompt for an agent. Tiers are 100 apart so a usage boost (under 100) reorders within a tier, never
// across.
// ---------------------------------------------------------------------------------------------

var MATCH_EXACT = 600;
var MATCH_PREFIX = 500;
var MATCH_WORD_PREFIX = 400;
var MATCH_INITIALS = 300;
var MATCH_SUBSTRING = 200;
var MATCH_SUBSEQUENCE = 100;

/** Combining marks NFD leaves behind (V4 has no \p{M}): the diacritical blocks Latin, Greek and Cyrillic use. */
var COMBINING_MARKS = /[\u0300-\u036f\u1ab0-\u1aff\u1dc0-\u1dff\u20d0-\u20ff\ufe20-\ufe2f]+/g;

/** Lowercase with accents stripped, so "Café" and "cafe" compare equal. */
function foldAccents(s) {
  var lower = s.toLowerCase();
  var nfd = typeof lower.normalize === "function" ? lower.normalize("NFD") : lower;
  return nfd.replace(COMBINING_MARKS, "");
}

/** The words of a folded string: runs of letters and digits. */
function searchWords(folded) {
  var out = [];
  var word = "";
  for (var i = 0; i < folded.length; i++) {
    var ch = folded.charAt(i);
    if (isLetterOrDigit(ch)) word += ch;
    else if (word !== "") {
      out.push(word);
      word = "";
    }
  }
  if (word !== "") out.push(word);
  return out;
}

function searchQuery(raw) {
  var text = foldAccents(ktTrim(raw));
  return { text: text, words: searchWords(text) };
}

/** How well a folded name matches a query: 0 for no match, higher is better. */
function matchTier(n, query) {
  var q = query.text;
  if (q === "") return 0;
  if (n === q) return MATCH_EXACT;
  if (startsWith(n, q)) return MATCH_PREFIX;
  var qw = query.words;
  var nw = searchWords(n);
  var all = qw.length > 0;
  for (var i = 0; all && i < qw.length; i++) {
    var hit = false;
    for (var j = 0; j < nw.length && !hit; j++) hit = startsWith(nw[j], qw[i]);
    all = hit;
  }
  if (all) return MATCH_WORD_PREFIX;
  if (qw.length === 1 && q.length >= 2 && nw.length > 1 && initialsStart(nw, q)) return MATCH_INITIALS;
  if (n.indexOf(q) >= 0) return MATCH_SUBSTRING;
  if (qw.length === 1 && isSubsequence(q, n)) return MATCH_SUBSEQUENCE;
  return 0;
}

function initialsStart(nameWords, q) {
  if (q.length > nameWords.length) return false;
  for (var i = 0; i < q.length; i++) if (nameWords[i].charAt(0) !== q.charAt(i)) return false;
  return true;
}

function isSubsequence(needle, hay) {
  var i = 0;
  for (var j = 0; j < hay.length; j++) if (i < needle.length && hay.charAt(j) === needle.charAt(i)) i++;
  return i === needle.length;
}

/** Whether Enter should open the top match rather than ask the agent: a short query that names it well. */
function isStrongMatch(score, query) {
  return score >= MATCH_INITIALS && query.indexOf("\n") < 0 && searchWords(foldAccents(query)).length <= 2;
}

// rank() and strongMatch() read a map by its name and alias, as the bar reads apps; a text matches as it is.
function rankText(v) {
  return v === null || v === undefined ? null : toStr(v);
}

function rankField(v, name) {
  return v instanceof OMap ? v.get(name) : null;
}

function rankName(v) {
  var t = rankText(v instanceof OMap ? rankField(v, "name") : v);
  return t === null ? "" : t;
}

function rankAlias(v) {
  return rankText(rankField(v, "alias"));
}

/** The items that match a query, best first; a boost (0-99) breaks ties within a tier; an alias matches too. */
function rankMatches(items, query, name, boost, alias) {
  var q = searchQuery(query);
  if (q.text === "") return [];
  var hits = [];
  for (var i = 0; i < items.length; i++) {
    var item = items[i];
    var n = name(item);
    var folded = foldAccents(n);
    var score = matchTier(folded, q);
    var al = alias(item);
    if (al !== null) score = Math.max(score, matchTier(foldAccents(al), q));
    if (score > 0) hits.push({ item: item, score: score, order: score + Math.max(0, Math.min(99, boost(item))), length: n.length, folded: folded });
  }
  return stableSort(hits, function (x, y) {
    if (x.order !== y.order) return y.order - x.order;
    if (x.length !== y.length) return x.length - y.length;
    return x.folded < y.folded ? -1 : x.folded > y.folded ? 1 : 0;
  });
}

// owl 11: chunk(list, n), the list in lists of n, the last one shorter: rows of a grid built by hand.
def("chunk", new Builtin(2, 2, function (a) {
  var l = a.list(0);
  a.tick(l.length);
  var size = Math.max(1, a.int(1, 1));
  var out = [];
  for (var i = 0; i < l.length; i += size) out.push(l.slice(i, i + size));
  return capped(out);
}));
// owl 11: the matches of a query best first, as the bar ranks apps: by a map's name (and alias), with its score as the boost.
def("rank", new Builtin(2, 2, function (a) {
  var l = a.list(0);
  a.tick(l.length * 4);
  var ranked = rankMatches(l, a.str(1), rankName, function (v) {
    var sc = num(rankField(v, "score"));
    return toInt((sc === null ? 0 : sc) * 10);
  }, rankAlias);
  return capped(ranked.map(function (h) {
    return h.item;
  }));
}));
// owl 11: whether Enter in the bar would open this match rather than ask the agent; the tiers stay the launcher's.
def("strongMatch", new Builtin(2, 2, function (a) {
  var item = a.get(0);
  var q = a.str(1);
  var query = searchQuery(q);
  var score = matchTier(foldAccents(rankName(item)), query);
  var al = rankAlias(item);
  if (al !== null) score = Math.max(score, matchTier(foldAccents(al), query));
  return isStrongMatch(score, q);
}));
def("unique", new Builtin(1, 1, function (a) {
  return capped(distinct(a.list(0)));
}));
def("flatten", new Builtin(1, 2, function (a) {
  var l = a.list(0);
  a.tick(l.length);
  return capped(flattenList(l, Math.min(a.int(1, 1), 64)));
}));
def("shuffle", new Builtin(1, 2, function (a) {
  var l = a.list(0);
  a.tick(l.length);
  var host = a.host;
  return capped(shuffled(l, a.size > 1 ? seeded(a.get(1)) : function () {
    return randomOf(host);
  }));
}, false));
def("random", new Builtin(0, 2, function (a) {
  var r = randomOf(a.host);
  if (a.size === 0) return r;
  if (a.size === 1) return Math.floor(r * Math.max(Math.floor(a.num(0)), 0)) + 0;
  var lo = Math.ceil(Math.min(a.num(0), a.num(1)));
  var hi = Math.floor(Math.max(a.num(0), a.num(1)));
  return hi < lo ? lo : lo + Math.floor(r * (hi - lo + 1));
}, false));
def("hash", new Builtin(1, 16, function (a) {
  return hashValues(a.args);
}));
def("keys", new Builtin(1, 1, function (a) {
  var v = a.get(0);
  return v instanceof OMap ? capped(Array.from(v.m.keys())) : [];
}));
def("values", new Builtin(1, 1, function (a) {
  var v = a.get(0);
  return v instanceof OMap ? capped(Array.from(v.m.values())) : [];
}));
def("entries", new Builtin(1, 1, function (a) {
  var v = a.get(0);
  return v instanceof OMap ? capped(entriesOf(v)) : [];
}));
def("get", new Builtin(2, 3, function (a) {
  var v = member(a.get(0), a.str(1));
  return v !== null ? v : a.get(2);
}));
def("set", new Builtin(3, 3, function (a) {
  return edited(a.get(0), a.get(1), a.get(2));
}));
def("remove", new Builtin(2, 2, function (a) {
  return edited(a.get(0), a.get(1), undefined);
}));
def("merge", new Builtin(1, 16, function (a) {
  var m = new Map();
  for (var i = 0; i < a.size; i++) {
    var o = a.args[i];
    if (o instanceof OMap) {
      o.m.forEach(function (v, k) {
        m.set(k, v);
      });
    }
  }
  return new OMap(m);
}));
def("reduce", new Builtin(3, 3, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length);
  var acc = a.get(2);
  for (var i = 0; i < l.length; i++) acc = f.call([acc, l[i], i]);
  return acc;
}));
def("scan", new Builtin(3, 3, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length);
  var acc = a.get(2);
  var out = [];
  for (var i = 0; i < l.length; i++) {
    acc = f.call([acc, l[i], i]);
    out.push(acc);
  }
  return capped(out);
}));
def("groupBy", new Builtin(2, 2, function (a) {
  var f = a.fn(1);
  var l = a.list(0);
  a.tick(l.length);
  var m = new Map();
  for (var i = 0; i < l.length; i++) {
    var k = toStr(f.call([l[i]]));
    var g = m.get(k);
    if (!g) {
      g = [];
      m.set(k, g);
    }
    g.push(l[i]);
  }
  return new OMap(m);
}));
def("toJson", new Builtin(1, 1, function (a) {
  var s = Json.write(a.get(0));
  if (s === null) throw new WidgetError("toJson takes numbers, text, lists and maps, not colors or functions");
  return s;
}));

// colors
def("rgb", new Builtin(3, 4, function (a) {
  return rgbCol(a.num(0), a.num(1), a.num(2), a.num(3, 1));
}));
def("hsl", new Builtin(3, 4, function (a) {
  return hslCol(a.num(0), a.num(1), a.num(2), a.num(3, 1));
}));
def("alpha", new Builtin(2, 2, function (a) {
  var c = colorOf(a.get(0));
  if (c === null) throw new WidgetError("alpha() needs a color");
  var f = Math.fround(coerceIn(Math.fround(a.num(1)), 0, 1));
  return new Col(c.theme, c.argb, Math.fround(c.alpha * f));
}));
def("mix", new Builtin(3, 3, function (a) {
  var x = argbOf(a.get(0), a.host);
  if (x === null) throw new WidgetError("mix() needs colors");
  var y = argbOf(a.get(1), a.host);
  if (y === null) throw new WidgetError("mix() needs colors");
  var t = coerceIn(a.num(2), 0, 1);
  function ch(shift) {
    return toInt(((x >>> shift) & 0xff) * (1 - t) + ((y >>> shift) & 0xff) * t + 0.5) << shift;
  }
  return new Col(null, ch(24) | ch(16) | ch(8) | ch(0));
}, false));
def("spring", new Builtin(0, 2, function (a) {
  return omap(["type", "spring", "damping", a.num(0, 0.6), "stiffness", a.num(1, 300)]);
}));
def("tween", new Builtin(0, 2, function (a) {
  return omap(["type", "tween", "duration", a.num(0, 0.3), "easing", a.size > 1 ? a.str(1) : "ease"]);
}));
def("linear", new Builtin(5, 5, function (a) {
  return gradientOf(false, a, 4);
}));
def("radial", new Builtin(4, 4, function (a) {
  return gradientOf(true, a, 3);
}));

/** a.b on maps, list.0 on lists, length on lists and text. Missing is null, never an error. */
function member(v, name) {
  if (v instanceof OMap) return v.get(name);
  if (Array.isArray(v)) {
    var i = toIntOrNull(name);
    if (i !== null) {
      var j = i < 0 ? v.length + i : i;
      if (j >= 0 && j < v.length) return v[j];
    }
    return name === "length" ? v.length : null;
  }
  if (typeof v === "string") return name === "length" ? v.length : null;
  return null;
}

function index(v, i) {
  if (Array.isArray(v)) {
    var n = num(i);
    if (n === null) return null;
    var k = toInt(n);
    if (k < 0) k = v.length + k;
    return k >= 0 && k < v.length ? v[k] : null;
  }
  if (v instanceof OMap) return v.get(toStr(i));
  if (typeof v === "string") {
    var m = num(i);
    if (m === null) return null;
    var c = toInt(m);
    if (c < 0) c = v.length + c;
    return c >= 0 && c < v.length ? v.charAt(c) : null;
  }
  return null;
}

function arith(f) {
  return function (a, b) {
    if (typeof a === "number" && typeof b === "number") return f(a, b);
    var x = num(a);
    var y = num(b);
    return x === null || y === null ? null : f(x, y);
  };
}

function comparison(test) {
  return function (a, b) {
    if (typeof a === "number" && typeof b === "number") return test(dcompare(a, b));
    if (a === null || b === null) return false;
    return test(compareValues(a, b));
  };
}

/** "5" == 5 is true: command output is text, and widgets compare it with numbers all the time. */
function equalValues(a, b) {
  if (veq(a, b)) return true;
  if ((typeof a === "number" && typeof b === "string") || (typeof a === "string" && typeof b === "number")) {
    var x = num(a);
    return x !== null && x === num(b);
  }
  return false;
}

var OPERATORS = {
  "+": function (a, b) {
    if (typeof a === "number" && typeof b === "number") return a + b;
    if (Array.isArray(a) && Array.isArray(b)) return capped(a.concat(b));
    // Strings join as written ("- " + x keeps its space); only other values are formatted.
    if (typeof a === "string" || typeof b === "string") return (typeof a === "string" ? a : text(a)) + (typeof b === "string" ? b : text(b));
    var x = num(a);
    var y = num(b);
    return x !== null && y !== null ? x + y : null;
  },
  "-": arith(function (x, y) {
    return x - y;
  }),
  "*": arith(function (x, y) {
    return x * y;
  }),
  "/": arith(function (x, y) {
    return y === 0 ? 0 : x / y;
  }),
  "%": arith(function (x, y) {
    return y === 0 ? 0 : ((x % y) + y) % y;
  }),
  "==": function (a, b) {
    return equalValues(a, b);
  },
  "!=": function (a, b) {
    return !equalValues(a, b);
  },
  "<": comparison(function (c) {
    return c < 0;
  }),
  "<=": comparison(function (c) {
    return c <= 0;
  }),
  ">": comparison(function (c) {
    return c > 0;
  }),
  ">=": comparison(function (c) {
    return c >= 0;
  }),
};

/** Caps the work of one evaluation, so a widget can't freeze the shell with nested maps over big lists. */
function Budget(limit) {
  this.limit = limit || 200000;
  this.steps = 0;
  this.depth = 0;
}

Budget.prototype.run = function (f) {
  if (this.depth++ === 0) this.steps = 0;
  try {
    return f();
  } finally {
    this.depth--;
  }
};

Budget.prototype.tick = function (n) {
  this.steps += n === undefined ? 1 : n;
  if (this.steps > this.limit) throw new WidgetError("too much work in one update (over " + this.limit + " steps)");
};

// ---------------------------------------------------------------------------------------------
// Compiled code: expressions become closures over an Env, with constants folded
// ---------------------------------------------------------------------------------------------

/** A compiled expression: a constant (c) with its value (v), or a function of an Env (f). */
function Ev(isConst, value, f) {
  this.c = isConst;
  this.v = value;
  this.f = f;
}

Ev.prototype.run = function (env) {
  return this.c ? this.v : this.f(env);
};

function evOf(v) {
  return new Ev(true, v, null);
}

function evDyn(f) {
  return new Ev(false, undefined, f);
}

/** A let in a frame: worked out on first read and kept until anything the widget holds changes. */
function Cell(ev, safe, where) {
  this.ev = ev;
  this.safe = safe;
  this.where = where;
  this.gen = -1;
  this.tgen = -1;
  this.value = null;
  this.env = null;
}

/** A frame of local values; lookups are resolved to (depth, index) at compile time. */
function Env(host, parent, slots) {
  this.host = host;
  this.parent = parent;
  this.slots = slots;
}

Env.prototype.local = function (depth, index) {
  var e = this;
  while (depth-- > 0) e = e.parent;
  var s = e.slots[index];
  if (s instanceof Cell) {
    var gen = e.host.gen | 0;
    var tgen = e.host.tgen | 0;
    if (s.gen !== gen || s.tgen !== tgen) {
      s.gen = gen;
      s.tgen = tgen;
      // A component's parameters are worked out in the caller's frame; lets in their own.
      var at = s.env || e;
      s.value = s.safe ? e.host.evalSafe(s.ev, at, s.where) : s.ev.run(at);
    }
    return s.value;
  }
  return s === undefined ? null : s;
};

Env.prototype.child = function (values) {
  return new Env(this.host, this, values);
};

/** A frame of lets, each worked out in it on first read. */
Env.prototype.lets = function (evs, safe, where) {
  var slots = [];
  for (var i = 0; i < evs.length; i++) slots.push(new Cell(evs[i], safe, where));
  return new Env(this.host, this, slots);
};

function rootEnv(host) {
  return new Env(host, null, []);
}

/** A compiled handler: the names the event binds (x, y, dx, dy, value, old) and its statements. */
function Action(params, run) {
  this.params = params;
  this.run = run;
}

/** Host for folding constants: no slots, no theme, no clock. */
function ConstHost() {
  this.budget = new Budget();
  this.gen = 0;
  this.tgen = 0;
}
ConstHost.prototype.read = function () {
  throw new Error("not constant");
};
ConstHost.prototype.write = function () {
  throw new Error("not constant");
};
ConstHost.prototype.theme = function () {
  return null;
};
ConstHost.prototype.time = function () {
  return 0;
};
ConstHost.prototype.tile = function () {
  throw new Error("not constant");
};
ConstHost.prototype.act = function () {
  throw new Error("not constant");
};
ConstHost.prototype.evalSafe = function (ev, env) {
  return ev.run(env);
};

// ---------------------------------------------------------------------------------------------
// Compiler: checks a parsed file and compiles it. Names resolve to slots, expressions become
// closures with constants folded, and every node and property is validated, so the renderer
// never sees a malformed tree. Error messages are omalauncher's, word for word.
// ---------------------------------------------------------------------------------------------

var MAX_NODES = 500;
var MAX_SCREEN_NODES = 1000;
var MAX_ASSET_BYTES = 2 << 20;
var MAX_PAGE = 1000;
var MAX_ICON_CHARS = 16 * 1024;
var LINUX = "linux";
var IF_LINUX = "if Linux is installed: ";
var MAX_SHAPES = 8;
var FIXED_HOST = /^https?:\/\/[A-Za-z0-9.-]+(:[0-9]+)?\//;

var TIME_WORD = /\btime\b/;

/** Whether a Shader's code reads its `time` uniform: only then does it need a frame clock. */
function shaderReadsTime(code) {
  return TIME_WORD.test(code);
}

function Scope(parent, names, visible) {
  this.parent = parent;
  this.names = names;
  this.visible = visible === undefined ? names.length : visible;
}

function Compiler(ast, src) {
  this.ast = ast;
  this.src = src;
  this.root = new Scope(null, []);
  this.constHost = new ConstHost();
  this.constEnv = rootEnv(this.constHost);
  this.globals = [];
  this.slots = new Map();
  this.states = new Set();
  this.sources = new Set();
  this.components = new Map();
  this.commands = new Set();
  this.warnings = new Set();
  this.scripts = new Set();
  this.guest = false;
  this.animated = false;
  this.terminal = false;
  this.nodes = 0;
  this.maxNodes = MAX_NODES;
  this.inScreen = null;
  this.isFace = ast.kind === "face";
  this.screenAction = null;
  this.chance = false;
  this.openScreen = null;
  this.needs = null;
  this.depth = 0;
}

function fail(msg, pos) {
  throw new CompileError(msg, pos);
}

Compiler.prototype.since = function (feature, pos) {
  var v = SINCE.get(feature);
  if (v === undefined) return;
  if (v > (this.needs ? this.needs[0] : 1)) this.needs = [v, feature, pos];
};

Compiler.prototype.chancy = function (f) {
  var was = this.chance;
  this.chance = true;
  try {
    return f();
  } finally {
    this.chance = was;
  }
};

Compiler.prototype.checkLevel = function (level) {
  if (this.needs && level < this.needs[0]) fail(this.needs[1] + " needs owl " + this.needs[0] + ": add meta { owl: " + this.needs[0] + " }", this.needs[2]);
};

Compiler.prototype.program = function () {
  var self = this;
  var ast = this.ast;
  var body = ast.body;
  var metaFields = [];
  var i;
  for (i = 0; i < body.decls.length; i++) if (body.decls[i].t === "meta") metaFields = metaFields.concat(body.decls[i].fields);
  // Checked first: a newer widget likely uses nodes this core doesn't know, and would fail confusingly below.
  var levelField = null;
  for (i = 0; i < metaFields.length; i++) {
    if (metaFields[i].name === "owl") {
      levelField = metaFields[i];
      break;
    }
  }
  var level = 1;
  if (levelField) {
    var ln = num(this.constant(levelField.value, "meta values"));
    if (ln === null) fail("owl: takes a number, like owl: 1", levelField.pos);
    level = toInt(ln);
  }
  if (level > LEVEL) fail("this widget needs owl " + level + "; the launcher supports up to " + LEVEL + ", so update the launcher", levelField.pos);
  if (body.animations.length > 0) fail("animate belongs inside a node", body.animations[0].pos);
  // An app and a panel check their own (onBack, onSubmit).
  if (ast.kind !== "app" && ast.kind !== "panel") {
    for (i = 0; i < body.handlers.length; i++) {
      var h = body.handlers[i];
      if (h.name !== "onTap") fail("a " + ast.kind + " only takes onTap at the top level", h.pos);
    }
  }

  // Sources, state and assets first: lets and components may use any of them.
  for (i = 0; i < body.decls.length; i++) {
    var d = body.decls[i];
    if (d.t !== "meta" && d.t !== "trigger" && this.slots.has(d.name)) fail("'" + d.name + "' is already declared", d.pos);
    if (d.t === "source") {
      this.reserve(d.name, d.pos);
      this.sources.add(d.name);
    } else if (d.t === "state") {
      this.reserve(d.name, d.pos);
      this.states.add(d.name);
    } else if (d.t === "asset") {
      this.reserve(d.name, d.pos);
    }
  }
  for (i = 0; i < body.decls.length; i++) {
    var e = body.decls[i];
    if (e.t === "source") {
      this.globals[this.slots.get(e.name)] = this.source(e);
    } else if (e.t === "state") {
      var init = this.chancy(function () {
        return self.ex(e.init, self.root);
      });
      this.globals[this.slots.get(e.name)] = { t: "state", name: e.name, init: init, persist: e.persist, decl: e };
    } else if (e.t === "asset") {
      this.globals[this.slots.get(e.name)] = this.asset(e);
    } else if (e.t === "let") {
      var g = this.let(e);
      this.reserve(e.name, e.pos);
      this.globals[this.slots.get(e.name)] = g;
    } else if (e.t === "component") {
      if (this.components.has(e.name) || KINDS.has(e.name)) fail("'" + e.name + "' is already a node", e.pos);
      this.components.set(e.name, this.component(e));
    }
  }
  // After every declaration, so a trigger can read lets declared below it.
  var triggers = [];
  for (i = 0; i < body.decls.length; i++) if (body.decls[i].t === "trigger") triggers.push(this.trigger(body.decls[i]));

  var props = new Map();
  for (i = 0; i < body.props.length; i++) props.set(body.props[i].name, body.props[i]);
  var meta = new Map();
  for (i = 0; i < metaFields.length; i++) meta.set(metaFields[i].name, this.constant(metaFields[i].value, "meta values"));
  var reqFields = [];
  for (i = 0; i < body.decls.length; i++) if (body.decls[i].t === "requires") reqFields = reqFields.concat(body.decls[i].fields);
  var requires = this.requires(reqFields);
  if (ast.kind === "app") return this.app(body, meta, level, requires, triggers);
  if (ast.kind === "panel") return this.panel(body, meta, level, requires, triggers);
  // A face is a widget that fills a home page of its own, the whole screen: it gets a screen's room, and no tile's size.
  var allowed = this.isFace ? FACE_PROPS : WIDGET_PROPS;
  for (i = 0; i < body.props.length; i++) {
    var p = body.props[i];
    if (allowed.indexOf(p.name) < 0) fail("unknown " + ast.kind + " property '" + p.name + "' (" + allowed.join(", ") + ")", p.pos);
  }
  if (this.isFace) {
    this.since(FACE_FILE, 0);
    this.maxNodes = MAX_SCREEN_NODES;
  }
  var screens = body.items.filter(function (it) {
    return it.t === "node" && it.type === "screen";
  });
  if (screens.length > 1) fail("a " + ast.kind + " has one screen { }", screens[1].pos);
  this.inScreen = false;
  var rootNodes = this.items(body.items.filter(function (it) {
    return screens.indexOf(it) < 0;
  }), this.root, "UI");
  if (rootNodes.length === 0) fail("a widget needs at least one node, like Text { text: \"hi\" }", 0);
  var tileNodes = this.nodes;
  var screen = screens.length > 0 ? this.screen(screens[0]) : null;
  var onTap = body.handlers.length > 0 ? this.handler(body.handlers[0], this.root) : null;
  if (screen === null && this.screenAction !== null) fail("screen() and close() need a screen { } block in the widget", this.screenAction);
  var background = null;
  if (props.has("background")) {
    var bp = props.get("background");
    if (this.gradient(bp.value)) this.since(GRADIENT_BACKGROUND, bp.pos);
    background = this.ex(bp.value, this.root);
  }
  // Whether the status bar stays over a face, read as it changes.
  var statusBar = props.has("statusBar") ? this.ex(props.get("statusBar").value, this.root) : null;
  this.checkLevel(level);

  var size = props.has("size") ? this.cells(props.get("size")) : null;
  var minSize = props.has("minSize") ? this.cells(props.get("minSize")) : [1, 1];
  var page;
  if (props.has("page")) {
    var pg = this.constInt(props.get("page"));
    page = this.isFace ? coerceIn(pg, -MAX_PAGE, MAX_PAGE) : coerceIn(pg, 1, MAX_PAGE);
  } else {
    page = this.isFace ? 0 : 1;
  }
  var order = props.has("order") ? this.constInt(props.get("order")) : 0;
  var padding = 12;
  if (props.has("padding")) {
    var pn = num(this.constant(props.get("padding").value, "padding"));
    if (pn !== null) padding = pn;
  }
  return this.result({
    name: ast.name !== null ? ast.name : "widget",
    meta: meta,
    level: level,
    size: size,
    isFace: this.isFace,
    statusBar: statusBar,
    kind: ast.kind,
    minSize: minSize,
    page: page,
    order: order,
    padding: padding,
    background: background,
    root: rootNodes,
    screen: screen ? screen[0] : null,
    screenTitle: screen ? screen[1] : null,
    onTap: onTap,
    triggers: triggers,
    requires: requires,
    nodeCount: tileNodes,
  });
};

/** What both kinds of file end with: the declarations and what was found compiling them. */
Compiler.prototype.result = function (r) {
  r.globals = this.globals;
  r.commands = Array.from(this.commands);
  r.warnings = Array.from(this.warnings);
  var reqCount = 0;
  r.requires.forEach(function () {
    reqCount++;
  });
  r.needsLinux = this.guest || reqCount > 0;
  var programs = new Set();
  this.scripts.forEach(function (s) {
    var ps = ShellWords.programs(s);
    for (var i = 0; i < ps.length; i++) programs.add(ps[i]);
  });
  r.programs = Array.from(programs).sort();
  r.animated = this.animated;
  r.terminal = this.terminal;
  r.components = this.components;
  return r;
};

/** An app: the file is a screen of its own, so its nodes are the screen's, with no tile and no screen { }. */
Compiler.prototype.app = function (body, meta, level, requires, triggers) {
  var self = this;
  var i;
  this.since(APP_FILE, 0);
  for (i = 0; i < body.props.length; i++) {
    var p = body.props[i];
    if (["title", "icon", "back", "edge", "statusBar"].indexOf(p.name) < 0) fail("an app only takes title, icon, back, edge and statusBar (no size or page: it isn't a tile)", p.pos);
  }
  function prop(name) {
    for (var j = 0; j < body.props.length; j++) if (body.props[j].name === name) return body.props[j];
    return null;
  }
  // Whether the status bar stays over the app, read as it changes, as on a face.
  var statusBarProp = prop("statusBar");
  var statusBar = null;
  if (statusBarProp) {
    this.since(APP_STATUS_BAR, statusBarProp.pos);
    statusBar = this.ex(statusBarProp.value, this.root);
  }
  // Drawn under the navigation bar: fixed in the file.
  var edge = false;
  var edgeProp = prop("edge");
  if (edgeProp) {
    if (!(edgeProp.value.t === "lit" && typeof edgeProp.value.v === "boolean")) fail("edge is true or false, not an expression", edgeProp.pos);
    edge = edgeProp.value.v;
  }
  // The drawer draws the icon before the app runs: an SVG, or an asset's image.
  var iconProp = prop("icon");
  var iconImage = null;
  var icon = null;
  if (iconProp && iconProp.value.t === "name") {
    var n = iconProp.value;
    var asset = null;
    for (i = 0; i < this.globals.length; i++) {
      var g = this.globals[i];
      if (g && g.t === "asset" && g.name === n.name) {
        asset = g;
        break;
      }
    }
    if (!asset) fail("icon names an asset: asset logo = base64\"...\" and icon: logo", n.pos);
    iconImage = asset.base64;
  }
  if (iconProp && iconImage === null) {
    var svg = iconProp.value.t === "lit" && typeof iconProp.value.v === "string" ? ktTrim(iconProp.value.v) : null;
    if (svg === null) fail("icon is an SVG in a string (icon: \"\"\"<svg ...>...</svg>\"\"\") or an asset's name (icon: logo)", iconProp.pos);
    if (!startsWith(svg, "<svg") || !endsWith(svg, "</svg>")) fail("icon should be one <svg>...</svg> element", iconProp.pos);
    if (svg.length > MAX_ICON_CHARS) fail("icon is over " + MAX_ICON_CHARS / 1024 + " KB; keep it a simple shape, or use a PNG asset", iconProp.pos);
    icon = svg;
  }
  for (i = 0; i < body.handlers.length; i++) {
    if (body.handlers[i].name !== "onBack") fail("handlers go on the nodes inside an app; only onBack goes at its top", body.handlers[i].pos);
  }
  // Back goes up a level inside the app while `back` is true, and closes it otherwise.
  var backProp = prop("back");
  var onBackHandler = null;
  for (i = 0; i < body.handlers.length; i++) {
    if (body.handlers[i].name === "onBack") {
      onBackHandler = body.handlers[i];
      break;
    }
  }
  if ((backProp === null) !== (onBackHandler === null)) {
    fail("back and onBack go together: back: view != \"list\" says when Back goes up a level, onBack: view = \"list\" does it", backProp ? backProp.pos : onBackHandler.pos);
  }
  for (i = 0; i < body.items.length; i++) {
    if (body.items[i].t === "node" && body.items[i].type === "screen") fail("an app is a screen already: put its nodes at the top, without screen { }", body.items[i].pos);
  }
  this.nodes = 0;
  this.maxNodes = MAX_SCREEN_NODES;
  this.inScreen = true;
  var tree = this.items(body.items, this.root, "UI");
  if (tree.length === 0) fail("an app needs at least one node, like Text { text: \"hi\" }", 0);
  if (this.openScreen !== null) fail("screen() opens a widget's screen { }; an app is open already, and close() closes it", this.openScreen);
  this.checkLevel(level);
  // As omalauncher: title, back and onBack compile after the level check.
  var titleProp = prop("title");
  var screenTitle = titleProp ? this.ex(titleProp.value, this.root) : null;
  var back = backProp ? this.ex(backProp.value, this.root) : null;
  var onBack = onBackHandler ? this.handler(onBackHandler, this.root) : null;
  return this.result({
    name: this.ast.name !== null ? this.ast.name : "app",
    meta: meta,
    level: level,
    size: null,
    isFace: false,
    statusBar: statusBar,
    kind: "app",
    minSize: [1, 1],
    page: 1,
    order: 0,
    padding: 12,
    background: null,
    root: [],
    screen: tree,
    screenTitle: screenTitle,
    back: back,
    onBack: onBack,
    edge: edge,
    onTap: null,
    triggers: triggers,
    requires: requires,
    nodeCount: this.nodes,
    icon: icon,
    iconImage: iconImage,
  });
};

/**
 * A panel: the file is a view of its own, which a swipe up (the app drawer) or down on home opens, picked in
 * gesture settings. The launcher draws the backdrop and moves it with the finger; the prompt bar stays under a
 * panel opened by swiping up, and `query` is its text. No title, icon or frame: its nodes are the whole of it.
 */
Compiler.prototype.panel = function (body, meta, level, requires, triggers) {
  var i;
  this.since(PANEL_FILE, 0);
  for (i = 0; i < body.props.length; i++) {
    if (body.props[i].name !== "enter") {
      fail("a panel only takes enter (what the prompt bar says Enter does); the launcher frames it, and gesture settings pick which swipe opens it", body.props[i].pos);
    }
  }
  for (i = 0; i < body.handlers.length; i++) {
    var hn = body.handlers[i].name;
    if (hn !== "onSubmit" && hn !== "onKey") {
      fail("handlers go on the nodes inside a panel; only onSubmit (Enter in the prompt bar) and onKey (its arrow and Tab keys) go at its top", body.handlers[i].pos);
    }
  }
  for (i = 0; i < body.items.length; i++) {
    if (body.items[i].t === "node" && body.items[i].type === "screen") fail("a panel is a screen already: put its nodes at the top, without screen { }", body.items[i].pos);
  }
  this.nodes = 0;
  this.maxNodes = MAX_SCREEN_NODES;
  this.inScreen = true;
  var tree = this.items(body.items, this.root, "UI");
  if (tree.length === 0) fail("a panel needs at least one node, like Text { text: \"hi\" }", 0);
  if (this.openScreen !== null) fail("screen() opens a widget's screen { }; a panel is open already, and close() closes it", this.openScreen);
  var onSubmit = null;
  var onKey = null;
  for (i = 0; i < body.handlers.length; i++) {
    var hd = body.handlers[i];
    if (hd.name === "onSubmit" && onSubmit === null) onSubmit = this.handler(hd, this.root);
  }
  for (i = 0; i < body.handlers.length; i++) {
    var hk = body.handlers[i];
    if (hk.name === "onKey" && onKey === null) {
      this.since("onKey", hk.pos);
      onKey = this.handler(hk, this.root);
    }
  }
  this.checkLevel(level);
  var enter = null;
  for (i = 0; i < body.props.length; i++) {
    if (body.props[i].name === "enter") {
      enter = this.ex(body.props[i].value, this.root);
      break;
    }
  }
  return this.result({
    name: this.ast.name !== null ? this.ast.name : "panel",
    meta: meta,
    level: level,
    size: null,
    isFace: false,
    statusBar: null,
    kind: "panel",
    minSize: [1, 1],
    page: 1,
    order: 0,
    padding: 12,
    background: null,
    root: [],
    screen: tree,
    screenTitle: null,
    onSubmit: onSubmit,
    onKey: onKey,
    enter: enter,
    onTap: null,
    triggers: triggers,
    requires: requires,
    nodeCount: this.nodes,
  });
};

/** The screen { } block: its nodes, and its title if it sets one. */
Compiler.prototype.screen = function (n) {
  this.since("screen", n.pos);
  var body = n.body;
  for (var i = 0; i < body.props.length; i++) if (body.props[i].name !== "title") fail("a screen only takes title (its nodes go inside it)", body.props[i].pos);
  if (body.handlers.length > 0) fail("handlers go on the nodes inside a screen", body.handlers[0].pos);
  if (body.animations.length > 0) fail("animate belongs inside a node", body.animations[0].pos);
  this.nodes = 0;
  this.maxNodes = MAX_SCREEN_NODES;
  this.inScreen = true;
  var tree = this.items(body.items, this.root, "UI");
  if (tree.length === 0) fail("a screen needs at least one node", n.pos);
  return [tree, body.props.length > 0 ? this.ex(body.props[0].value, this.root) : null];
};

Compiler.prototype.reserve = function (name, pos) {
  if (THEME.has(name) || name === "pi" || name === "transparent" || name === "time") fail("'" + name + "' is a built-in name", pos);
  this.slots.set(name, this.globals.length);
  this.globals.push(null);
  return this.globals.length - 1;
};

/**
 * Lists a command for review, and its text for the program list. Fixed text as it is; put together
 * while the widget runs, its shapes when every value goes in through sh(...), and "[what] built
 * from widget values" when one doesn't.
 */
Compiler.prototype.listCommand = function (e, ev, s, what, prefix) {
  prefix = prefix || "";
  if (ev.c && typeof ev.v === "string") {
    this.scripts.add(ev.v);
    this.commands.add(prefix + ev.v);
    return;
  }
  var shapes = this.shapes(e, s, "sh");
  if (shapes !== null && !shapes.every(ShellWords.quotable)) shapes = null;
  if (shapes === null) {
    this.commands.add(prefix + what + " built from widget values");
    return;
  }
  for (var i = 0; i < shapes.length; i++) {
    this.scripts.add(replaceAllText(replaceAllText(shapes[i], VALUE, "\"$v\""), NUMBER, "0"));
    this.commands.add(prefix + shapes[i]);
  }
};

/** What [e] can turn out as, one string per way, each sh(...) as VALUE and each number as NUMBER; null when a value goes in any other way. */
Compiler.prototype.shapes = function (e, s, value) {
  var ev = this.ex(e, s);
  if (ev.c) {
    var c = ev.v;
    if (typeof c === "string" || typeof c === "number") return [toStr(c)];
    if (c === null && value === "enc") return [];
    return null;
  }
  function join(a, b) {
    var out = [];
    for (var i = 0; i < a.length; i++) for (var j = 0; j < b.length; j++) out.push(a[i] + b[j]);
    return out;
  }
  var out = null;
  var i;
  if (e.t === "interp") {
    out = [""];
    for (i = 0; i < e.parts.length; i++) {
      var sp = this.shapes(e.parts[i], s, value);
      if (sp === null) return null;
      out = join(out, sp);
    }
  } else if (e.t === "binary") {
    if (e.op === "+") {
      var a = this.shapes(e.a, s, value);
      if (a === null) return null;
      var b = this.shapes(e.b, s, value);
      if (b === null) return null;
      out = join(a, b);
    }
  } else if (e.t === "cond") {
    var x = this.shapes(e.a, s, value);
    if (x === null) return null;
    var y = this.shapes(e.b, s, value);
    if (y === null) return null;
    out = x.concat(y);
  } else if (e.t === "call") {
    if (e.name === value) out = [VALUE];
    else if (NUMBERS.has(e.name)) out = [NUMBER];
  } else if (e.t === "name") {
    var ct = this.constText(e, s);
    if (ct !== null) out = [ct];
  }
  if (out === null) return null;
  out = distinct(out);
  return out.length <= MAX_SHAPES ? out : null;
};

/** An image src, sound or font that is, or starts as, an https URL: owl 8 for images, and listed as "[what] GET <url>". */
Compiler.prototype.webFile = function (e, s, what) {
  if (e.t === "cond") {
    this.webFile(e.a, s, what);
    this.webFile(e.b, s, what);
    return;
  }
  var whole = this.constText(e, s);
  var start = whole !== null ? whole : this.constantStart(e, s);
  if (startsWith(start, "http://")) fail(what + "s load over https only", e.pos);
  if (!startsWith(start, "https://")) return;
  if (what === "image") this.since(WEB_IMAGE, e.pos);
  this.commands.add(what + " GET " + (whole !== null ? whole : start + "…"));
};

/** A font that isn't one of the words names a font file: an asset, a file or a URL (owl 10). */
Compiler.prototype.font = function (e, s) {
  if (e.t === "cond") {
    this.font(e.a, s);
    this.font(e.b, s);
    return;
  }
  var words = ENUMS.get("font");
  if (e.t === "name" && words.has(e.name)) return;
  var txt = this.constText(e, s);
  if (txt !== null && words.has(txt)) return;
  var asset = false;
  if (e.t === "name") {
    for (var i = 0; i < this.globals.length; i++) {
      var g = this.globals[i];
      if (g && g.t === "asset" && g.name === e.name) asset = true;
    }
  }
  if (txt !== null || asset || e.t === "interp") this.since(FONT_FILE, e.pos);
  this.webFile(e, s, "font");
};

/** The text [e] starts with whatever its values turn out to be. */
Compiler.prototype.constantStart = function (e, s) {
  if (e.t === "interp") {
    var out = "";
    for (var i = 0; i < e.parts.length; i++) {
      var c = this.constText(e.parts[i], s);
      if (c === null) return out + this.constantStart(e.parts[i], s);
      out += c;
    }
    return out;
  }
  if (e.t === "binary") {
    if (e.op !== "+") return "";
    var a = this.constText(e.a, s);
    return a !== null ? a + this.constantStart(e.b, s) : this.constantStart(e.a, s);
  }
  var t = this.constText(e, s);
  return t === null ? "" : t;
};

/** [e]'s text if it's fixed: a literal, a top-level let that is one, or "${base}a.svg". */
Compiler.prototype.constText = function (e, s) {
  if (e.t === "interp") {
    var out = "";
    for (var i = 0; i < e.parts.length; i++) {
      var c = this.constText(e.parts[i], s);
      if (c === null) return null;
      out += c;
    }
    return out;
  }
  var ev = this.ex(e, s);
  var has = ev.c;
  var v = ev.v;
  if (!has && e.t === "name") {
    var ref = this.lookup(e.name, s);
    if (ref && ref.slot !== undefined) {
      var g = this.globals[ref.slot];
      if (g && g.t === "let" && g.value.c) {
        has = true;
        v = g.value.v;
      }
    }
  }
  return has && (typeof v === "string" || typeof v === "number") ? toStr(v) : null;
};

Compiler.prototype.constant = function (e, what) {
  var ev = this.ex(e, this.root);
  if (!ev.c) fail(what + " must be constant", e.pos);
  return ev.v;
};

Compiler.prototype.constInt = function (p) {
  var n = num(this.constant(p.value, p.name));
  if (n === null) fail(p.name + " must be a number", p.pos);
  return toInt(n);
};

Compiler.prototype.cells = function (p) {
  var v = this.constant(p.value, p.name);
  var w = null;
  var h = null;
  if (Array.isArray(v)) {
    var a = v.length > 0 ? num(v[0]) : null;
    var b = v.length > 1 ? num(v[1]) : null;
    w = a === null ? null : toInt(a);
    h = b === null ? null : toInt(b);
  }
  if (!Array.isArray(v) || v.length !== 2 || w === null || h === null) fail(p.name + " is columns x rows, like 3x2", p.pos);
  return [Math.max(w, 1), Math.max(h, 1)];
};

Compiler.prototype.source = function (d) {
  var e = d.expr;
  var isCall = e.t === "call";
  if (d.status && !(isCall && (e.name === "cmd" || e.name === "http"))) fail("status only works on cmd(...) and http(...)", d.pos);
  if (d.optional) {
    if (!(isCall && (e.name === "cmd" || e.name === "stream" || e.name === "file"))) fail("optional only works on cmd(...), stream(...) and file(...), which need Linux", d.pos);
    this.since("optional", d.pos);
  }
  var listed = d.optional ? IF_LINUX : "";
  // NaN would poll without pause.
  var every = null;
  if (d.every) {
    every = num(this.constant(d.every, "every"));
    if (every !== null && every !== every) every = null;
  }
  var timeout = 10;
  if (d.timeout) {
    var tn = num(this.constant(d.timeout, "timeout"));
    if (tn !== null) timeout = toInt(tn);
  }
  function src(kind, arg, ev, json, to, extra) {
    var g = { t: "source", name: d.name, kind: kind, arg: arg, every: ev, json: json, timeout: to, status: false, headers: null, optional: false, decl: d };
    if (extra) {
      for (var k in extra) if (Object.prototype.hasOwnProperty.call(extra, k)) g[k] = extra[k];
    }
    return g;
  }
  if (isCall && e.name === "http") {
    if (e.args.length < 1 || e.args.length > 2 || e.named.length > 0) fail("http(\"https://...\") takes a URL and optionally a map of headers", e.pos);
    var url = this.ex(e.args[0], this.root);
    if (url.c && typeof url.v === "string" && !startsWith(url.v, "https://") && !startsWith(url.v, "http://")) fail("http takes an http:// or https:// URL", e.args[0].pos);
    this.listUrl("http GET", e.args[0], url, this.root);
    var headers = e.args.length > 1 ? this.ex(e.args[1], this.root) : null;
    return src("http", url, Math.max(every === null ? 60 : every, 5), d.json, coerceIn(timeout, 1, 300), { status: d.status, headers: headers });
  }
  if (isCall && (e.name === "cmd" || e.name === "stream")) {
    if (e.args.length !== 1 || e.named.length > 0) fail(e.name + "(\"command\") takes one command", e.pos);
    var arg = this.ex(e.args[0], this.root);
    this.listCommand(e.args[0], arg, this.root, e.name + "(…)", listed);
    if (!d.optional) this.guest = true;
    return src(e.name, arg, Math.max(every === null ? 60 : every, 1), d.json, coerceIn(timeout, 1, 300), { status: d.status, optional: d.optional });
  }
  if (isCall && e.name === "file") {
    if (e.args.length !== 1 || e.named.length > 0) fail("file(\"~/path\") takes one path", e.pos);
    if (d.every || d.timeout) fail("file(...) updates when the file changes; it takes no every or timeout", d.pos);
    var path = this.ex(e.args[0], this.root);
    if (path.c && typeof path.v === "string" && !startsWith(path.v, "/") && !startsWith(path.v, "~/")) fail("file takes a path starting with / or ~/", e.args[0].pos);
    this.commands.add(listed + "read file " + (path.c && typeof path.v === "string" ? path.v : "(a path built from widget values)"));
    this.since("file", e.pos);
    if (!d.optional) this.guest = true;
    return src("file", path, 0, d.json, 0, { optional: d.optional });
  }
  if (e.t === "name" && e.name === "clock") return src("clock", null, Math.max(every === null ? 1 : every, 0.1), false, 0);
  if (e.t === "member" && e.e.t === "name" && e.e.name === "android") {
    if (ANDROID.indexOf(e.name) < 0) fail("unknown android source '" + e.name + "' (" + ANDROID.join(", ") + ")", e.pos);
    this.since("android." + e.name, e.pos);
    if (e.name === "notifications") this.commands.add("read Android notifications (apps, titles and text)");
    if (e.name === "apps") this.commands.add("read installed Android apps (names, packages and icons)");
    if (e.name === "recent") this.commands.add("read the recently opened apps");
    if (e.name === "drawer") this.commands.add("read the launcher's apps (names and icons)");
    return src("android." + e.name, null, Math.max(every === null ? 60 : every, 1), false, 0);
  }
  fail("a source is cmd(\"...\"), stream(\"...\"), http(\"...\"), file(\"...\"), clock, or android." + ANDROID.join("/"), e.pos);
};

Compiler.prototype.requires = function (fields) {
  var out = new Map();
  for (var i = 0; i < fields.length; i++) {
    var f = fields[i];
    var valid = MANAGERS.get(f.name);
    if (!valid) fail("unknown package manager '" + f.name + "' (" + Array.from(MANAGERS.keys()).join(", ") + ")", f.pos);
    var v = this.constant(f.value, "requires");
    var names;
    if (typeof v === "string") names = [v];
    else if (Array.isArray(v)) {
      names = v.map(function (x) {
        if (typeof x !== "string") fail("package names are strings, like \"jq\"", f.value.pos);
        return x;
      });
    } else fail(f.name + " takes a list of package names, like [\"jq\", \"curl\"]", f.value.pos);
    for (var j = 0; j < names.length; j++) if (!valid.test(names[j])) fail("'" + names[j] + "' isn't a valid " + f.name + " package name", f.value.pos);
    var list = out.get(f.name);
    if (!list) {
      list = [];
      out.set(f.name, list);
    }
    var before = list.slice();
    for (var k = 0; k < names.length; k++) if (before.indexOf(names[k]) < 0) list.push(names[k]);
  }
  return out;
};

/** Bytes of strict base64 (Java's basic decoder), or -1 when it isn't valid. */
function base64Length(b64) {
  var pad = 0;
  var s = b64;
  while (s.length > 0 && s.charAt(s.length - 1) === "=" && pad < 3) {
    s = s.substring(0, s.length - 1);
    pad++;
  }
  if (!/^[A-Za-z0-9+\/]*$/.test(s)) return -1;
  var rem = s.length % 4;
  if (rem === 1) return -1;
  if (pad > 0 && (pad > 2 || (s.length + pad) % 4 !== 0)) return -1;
  return Math.floor((s.length * 3) / 4);
}

Compiler.prototype.asset = function (d) {
  var n = base64Length(d.base64);
  if (n < 0) fail("asset '" + d.name + "' isn't valid base64", d.pos);
  if (n > MAX_ASSET_BYTES) fail("asset '" + d.name + "' is over 2 MB", d.pos);
  return { t: "asset", name: d.name, base64: d.base64, bytes: n, decl: d };
};

Compiler.prototype.let = function (d) {
  var v = d.value;
  if (v.t === "call" && (v.name === "history" || v.name === "prev")) {
    var of = v.args.length > 0 ? v.args[0] : null;
    if (!of) fail(v.name + "(value) needs a value", v.pos);
    if (v.name === "history") {
      var keep = 60;
      if (v.args.length > 1) {
        var kn = num(this.constant(v.args[1], "history length"));
        if (kn !== null) keep = toInt(kn);
      }
      return { t: "sampled", name: d.name, of: this.ex(of, this.root), keep: coerceIn(keep, 2, MAX_LIST), prev: false, persist: d.persist, decl: d };
    }
    if (d.persist) fail("only history(...) and state persist; prev(...) refills from the next sample", d.pos);
    return { t: "sampled", name: d.name, of: this.ex(of, this.root), keep: 2, prev: true, persist: false, decl: d };
  }
  if (d.persist) fail("a let is recomputed from what it reads; persist a state or a history(...) instead", d.pos);
  var value = this.ex(v, this.root);
  return { t: "let", name: d.name, value: value, decl: d, timeDep: this.readsTime(v, this.root) };
};

/**
 * Whether [e] reads `time`, itself or through a let that does: such lets are worked out again every
 * frame, the others only when what they read changes (omalauncher's derived states do the same).
 */
Compiler.prototype.readsTime = function (e, scope) {
  var self = this;
  function any(list, sc) {
    for (var i = 0; i < list.length; i++) if (self.readsTime(list[i], sc)) return true;
    return false;
  }
  switch (e.t) {
    case "lit":
      return false;
    case "name":
      var ref = this.lookup(e.name, scope);
      if (ref === null) return e.name === "time";
      if (ref.slot !== undefined) {
        var g = this.globals[ref.slot];
        return !!(g && g.t === "let" && g.timeDep);
      }
      return false;
    case "interp":
      return any(e.parts, scope);
    case "list":
      return any(e.items, scope);
    case "map":
      return any(e.entries.map(function (en) {
        return en[1];
      }), scope);
    case "unary":
      return this.readsTime(e.e, scope);
    case "binary":
      return this.readsTime(e.a, scope) || this.readsTime(e.b, scope);
    case "cond":
      return this.readsTime(e.c, scope) || this.readsTime(e.a, scope) || this.readsTime(e.b, scope);
    case "member":
      return this.readsTime(e.e, scope);
    case "index":
      return this.readsTime(e.e, scope) || this.readsTime(e.index, scope);
    case "call":
      return any(e.args, scope) || any(e.named.map(function (n) {
        return n[1];
      }), scope);
    case "lambda":
      return this.readsTime(e.body, new Scope(scope, e.params));
  }
  return true;
};

Compiler.prototype.trigger = function (d) {
  this.since(d.kind, d.pos);
  var expr;
  if (d.kind === "every") {
    var seconds = num(this.constant(d.expr, "every"));
    if (seconds === null) fail("every takes an interval, like every 10s { ... }", d.expr.pos);
    if (!(seconds >= 1)) fail("every runs at most once a second", d.expr.pos);
    expr = evOf(seconds);
  } else {
    expr = this.ex(d.expr, this.root);
  }
  if (d.kind !== "every" && expr.c) fail(d.kind + " needs a value that changes, like a state or a source", d.expr.pos);
  if (d.first) this.since(ON_FIRST, d.pos);
  var params = TRIGGER_PARAMS.get(d.kind) || [];
  return { kind: d.kind, expr: expr, action: this.handler({ name: d.kind, stmts: d.stmts, pos: d.pos }, this.root, params), pos: d.pos, first: d.first, decl: d };
};

Compiler.prototype.component = function (d) {
  var self = this;
  var body = d.body;
  if (body.props.length > 0 || body.handlers.length > 0) fail("a component's body holds nodes; put properties on a node inside it", d.pos);
  var scope = new Scope(this.root, d.params.map(function (p) {
    return p[0];
  }));
  var defaults = d.params.map(function (p) {
    return p[1] ? self.ex(p[1], self.root) : null;
  });
  return { params: d.params.map(function (p) {
    return p[0];
  }), defaults: defaults, body: this.items(body.items, scope, "UI"), decl: d };
};

// Items

Compiler.prototype.items = function (list, scope, mode) {
  var self = this;
  var lets = list.filter(function (it) {
    return it.t === "let";
  });
  if (lets.length === 0) {
    return list.map(function (it) {
      return self.item(it, scope, mode);
    });
  }
  // Local lets share one frame; each sees only the ones before it.
  var frame = new Scope(scope, lets.map(function (l) {
    return l.name;
  }), 0);
  var values = [];
  for (var i = 0; i < lets.length; i++) {
    values.push(this.ex(lets[i].value, frame));
    frame.visible++;
  }
  var rest = list.filter(function (it) {
    return it.t !== "let";
  }).map(function (it) {
    return self.item(it, frame, mode);
  });
  return [{ t: "lets", values: values, children: rest, pos: lets[0].pos, names: lets.map(function (l) {
    return l.name;
  }) }];
};

Compiler.prototype.noProps = function (body, where) {
  if (body.props.length > 0) fail("properties can't go inside " + where + "; use cond ? a : b on the property instead", body.props[0].pos);
  if (body.handlers.length > 0) fail("handlers can't go inside " + where, body.handlers[0].pos);
  if (body.animations.length > 0) fail("animate can't go inside " + where, body.animations[0].pos);
  if (body.decls.length > 0) fail("declarations belong at the top of the widget", body.decls[0].pos);
};

Compiler.prototype.item = function (it, scope, mode) {
  if (it.t === "if") {
    this.noProps(it.then, "if");
    if (it.orElse) this.noProps(it.orElse, "else");
    var cond = this.ex(it.cond, scope);
    var then = this.items(it.then.items, scope, mode);
    var orElse = it.orElse ? this.items(it.orElse.items, scope, mode) : [];
    return { t: "if", cond: cond, then: then, orElse: orElse, pos: it.pos };
  }
  if (it.t === "for") {
    this.noProps(it.body, "for");
    var list = this.ex(it.list, scope);
    var inner = new Scope(scope, [it.name, it.index !== null ? it.index : "\u0000index"]);
    var key = it.key ? this.ex(it.key, inner) : null;
    return { t: "for", list: list, key: key, body: this.items(it.body.items, inner, mode), pos: it.pos };
  }
  if (it.t === "call") {
    if (mode !== "DRAW") fail(it.call.name + "(...) draws, so it goes inside a Canvas", it.pos);
    return this.draw(it, scope);
  }
  if (it.t === "node") {
    if (mode === "DRAW") fail("a Canvas holds drawing calls like circle(...), not nodes", it.pos);
    return this.element(it, scope);
  }
  throw new Error("lets are gathered by items()");
};

Compiler.prototype.draw = function (it, scope) {
  var self = this;
  var c = it.call;
  var op = DRAW.get(c.name);
  if (!op) fail("unknown drawing call '" + c.name + "' (" + Array.from(DRAW.keys()).join(", ") + ")", c.pos);
  if (c.args.length < op.min || c.args.length > op.max) fail(c.name + " takes " + op.min + (op.max !== op.min ? "-" + op.max : "") + " values", c.pos);
  if (op.group && !it.body) fail(c.name + "(...) wraps drawing calls: " + c.name + "(...) { ... }", c.pos);
  if (!op.group && it.body) fail(c.name + "(...) takes no { } body", c.pos);
  var i;
  for (i = 0; i < c.named.length; i++) if (!DRAW_NAMED.has(c.named[i][0])) fail("unknown option '" + c.named[i][0] + "' (" + Array.from(DRAW_NAMED).join(", ") + ")", c.named[i][1].pos);
  this.since(c.name, c.pos);
  if (c.name === "image") this.webFile(c.args[0], scope, "image");
  if (c.name === "text" && c.named.some(function (n) {
    return TEXT_STYLE.has(n[0]);
  })) this.since(CANVAS_TEXT_STYLE, c.pos);
  for (i = 0; i < c.named.length; i++) {
    if (c.named[i][0] === "font") {
      this.font(c.named[i][1], scope);
      break;
    }
  }
  this.nodes++;
  var args = c.args.map(function (a) {
    return self.ex(a, scope);
  });
  var named = new Map();
  for (i = 0; i < c.named.length; i++) {
    var k = c.named[i][0];
    var v = c.named[i][1];
    named.set(k, this.enumOrNull(k, v, scope) || this.ex(v, scope));
  }
  var children = null;
  if (it.body) {
    this.noProps(it.body, c.name);
    children = this.items(it.body.items, scope, "DRAW");
  }
  return { t: "draw", op: c.name, args: args, named: named, children: children, pos: it.pos };
};

Compiler.prototype.element = function (n, scope) {
  if (++this.nodes > this.maxNodes) fail("more than " + this.maxNodes + " nodes; " + (this.maxNodes === MAX_NODES ? "widgets" : "screens and faces") + " should stay small", n.pos);
  if (n.type === "screen") fail("screen { } goes at the top of the widget, next to its nodes", n.pos);
  var body = n.body;
  if (body.decls.length > 0) fail("declarations belong at the top of the widget", body.decls[0].pos);
  var comp = this.components.get(n.type);
  if (comp) return this.use(n, comp, scope);
  var kind = KINDS.get(n.type);
  if (!kind) fail("unknown node '" + n.type + "' (" + Array.from(KINDS.keys()).concat(Array.from(this.components.keys())).join(", ") + ")", n.pos);
  var i;
  var props = new Map();
  for (i = 0; i < body.props.length; i++) {
    var p = body.props[i];
    if (!kind.props.has(p.name) && !COMMON.has(p.name)) fail(n.type + " has no property '" + p.name + "' (" + Array.from(kind.props).concat(Array.from(COMMON)).join(", ") + ")", p.pos);
    if (props.has(p.name)) fail("'" + p.name + "' is set twice", p.pos);
    // On a tile it would raise the keyboard whenever its page shows.
    if (p.name === "focus" && this.inScreen === false) fail("focus only works in a screen { }", p.pos);
    this.since(n.type + "." + p.name, p.pos);
    if (p.name === "reverse" && !body.props.some(function (q) { return q.name === "lazy"; })) fail("reverse lists a lazy " + n.type + " from its end: add lazy: true", p.pos);
    if (p.name === "background" && this.gradient(p.value)) this.since(GRADIENT_BACKGROUND, p.pos);
    if (p.name === "frost") this.since("frost", p.pos);
    if (p.name === "font") this.font(p.value, scope);
    props.set(p.name, this.prop(p, scope));
  }
  var handlers = new Map();
  for (i = 0; i < body.handlers.length; i++) {
    var h = body.handlers[i];
    if (!HANDLER_PARAMS.has(h.name)) fail("unknown handler '" + h.name + "' (" + Array.from(HANDLER_PARAMS.keys()).join(", ") + ")", h.pos);
    if (h.name === "onKey") fail("onKey goes at the top of a panel, next to onSubmit", h.pos);
    var kinds = HANDLER_KINDS.get(h.name);
    if (kinds && kinds.indexOf(n.type) < 0) fail(h.name + " only works on " + kinds.join(" and "), h.pos);
    if (h.name === "onLongPress" && this.inScreen === false && !this.isFace) {
      fail("long-press on a tile belongs to the home screen, which lifts it to move and resize it; onLongPress works in faces, apps and a screen { }", h.pos);
    }
    this.since(h.name, h.pos);
    handlers.set(h.name, this.handler(h, scope));
  }
  var animations = new Map();
  for (i = 0; i < body.animations.length; i++) {
    var a = body.animations[i];
    if (!ANIMATABLE.has(a.name)) fail("'" + a.name + "' can't animate (" + Array.from(ANIMATABLE).join(", ") + ")", a.pos);
    animations.set(a.name, this.ex(a.value, scope));
  }
  this.since(n.type, n.pos);
  // A tap outside or Back asks it to close; without a handler for that, nothing could.
  if (n.type === "Popup" && !handlers.has("onDismiss")) fail("a Popup needs onDismiss, run when a tap outside it or Back closes it: onDismiss: open = false", n.pos);
  if (n.type === "Terminal") {
    this.terminal = true;
    var command = props.get("command");
    if (!command) {
      this.commands.add("a terminal running the login shell");
    } else {
      var cp = null;
      for (i = 0; i < body.props.length; i++) if (body.props[i].name === "command") cp = body.props[i];
      this.listCommand(cp.value, command, scope, "Terminal command");
    }
    this.guest = true;
  }
  if (n.type === "Image") {
    for (i = 0; i < body.props.length; i++) {
      if (body.props[i].name === "src") {
        this.webFile(body.props[i].value, scope, "image");
        break;
      }
    }
  }
  // A shader animates only if its code reads `time`; code that's worked out at run time might.
  if (n.type === "Shader") {
    var code = props.get("code");
    if (!code || !code.c || shaderReadsTime(toStr(code.v))) this.animated = true;
  }
  if (kind.children === "NONE" && body.items.length > 0) fail(n.type + " can't hold other nodes", body.items[0].pos);
  var children = [];
  if (kind.children === "UI") children = this.items(body.items, scope, "UI");
  else if (kind.children === "DRAW") children = this.items(body.items, new Scope(scope, ["width", "height"]), "DRAW");
  return { t: "el", kind: n.type, props: props, handlers: handlers, animations: animations, children: children, pos: n.pos };
};

Compiler.prototype.use = function (n, c, scope) {
  var self = this;
  var body = n.body;
  if (body.items.length > 0) fail(n.type + " takes no child nodes", body.items[0].pos);
  if (body.handlers.length > 0 || body.animations.length > 0) fail("put handlers and animate inside the component", n.pos);
  var given = new Map();
  var i;
  for (i = 0; i < body.props.length; i++) given.set(body.props[i].name, body.props[i]);
  for (i = 0; i < body.props.length; i++) {
    var p = body.props[i];
    if (c.params.indexOf(p.name) < 0 && !COMMON.has(p.name)) fail(n.type + " has no parameter '" + p.name + "' (" + c.params.join(", ") + ")", p.pos);
  }
  var args = c.params.map(function (name, j) {
    if (given.has(name)) return self.ex(given.get(name).value, scope);
    if (c.defaults[j]) return c.defaults[j];
    fail(n.type + " needs '" + name + "'", n.pos);
  });
  var wrapper = new Map();
  for (i = 0; i < body.props.length; i++) {
    if (c.params.indexOf(body.props[i].name) < 0) wrapper.set(body.props[i].name, this.prop(body.props[i], scope));
  }
  for (i = 0; i < body.props.length; i++) {
    if (body.props[i].name === "frost" && c.params.indexOf("frost") < 0) {
      this.since("frost", body.props[i].pos);
      break;
    }
  }
  return { t: "use", component: n.type, args: args, wrapper: wrapper, body: c.body, pos: n.pos, params: c.params };
};

/** Whether a background is written as a gradient, or chooses one: they need owl 10 there. */
Compiler.prototype.gradient = function (e) {
  if (e.t === "call") return e.name === "linear" || e.name === "radial";
  if (e.t === "cond") return this.gradient(e.a) || this.gradient(e.b);
  if (e.t === "binary") return e.op === "??" && (this.gradient(e.a) || this.gradient(e.b));
  return false;
};

/** The word, even when a let, state, source or parameter has its name: align: top beside source top. */
Compiler.prototype.enumOrNull = function (name, e, scope) {
  var options = ENUMS.get(name);
  if (!options) return null;
  if (e.t === "name" && options.has(e.name)) return evOf(e.name);
  return null;
};

Compiler.prototype.prop = function (p, scope) {
  return this.enumOrNull(p.name, p.value, scope) || this.ex(p.value, scope);
};

/**
 * A handler. Its parameters (x, y, value, old, ...) are a frame of their own, always, also when there
 * are none: omalauncher leaves the frame out then, which misreads loop variables in onDismiss.
 */
Compiler.prototype.handler = function (h, scope, params) {
  var self = this;
  if (params === undefined) params = HANDLER_PARAMS.get(h.name) || [];
  var inner = new Scope(scope, params);
  var run = this.chancy(function () {
    return self.block(h.stmts, inner);
  });
  var name = h.name;
  return new Action(params, function (env, values) {
    var vals = [];
    for (var i = 0; i < params.length; i++) vals.push(values && values[i] !== undefined ? values[i] : null);
    var e = env.child(vals);
    // Handlers run from touch events: a failure is reported, never thrown into the UI.
    var budget = env.host.budget;
    if (budget.depth++ === 0) budget.steps = 0;
    try {
      run(e);
    } catch (x) {
      env.host.report(name + ": " + (x instanceof RangeError ? "too deeply nested" : errorMessage(x)));
    } finally {
      budget.depth--;
    }
  });
};

/** Handler statements, in order. A let opens a frame that the statements after it in its block see. */
Compiler.prototype.block = function (stmts, scope) {
  var steps = [];
  var s = scope;
  for (var i = 0; i < stmts.length; i++) {
    var st = stmts[i];
    if (st.t === "let") {
      this.since(HANDLER_LET, st.pos);
      // One name, one meaning: a let named like a state would read as the let but assign the state.
      if (this.slots.has(st.name) || this.lookup(st.name, s) !== null) fail("'" + st.name + "' is already a name here; give the let a name of its own", st.pos);
      var v = this.ex(st.value, s);
      s = new Scope(s, [st.name]);
      steps.push(letStep(v));
    } else if (st.t === "if") {
      this.since(HANDLER_IF, st.pos);
      var cond = this.ex(st.cond, s);
      var then = this.block(st.then, s);
      var orElse = this.block(st.orElse, s);
      steps.push(ifStep(cond, then, orElse));
    } else {
      steps.push(doStep(this.statement(st, s)));
    }
  }
  return function (env) {
    var e = env;
    for (var j = 0; j < steps.length; j++) e = steps[j](e);
    return e;
  };
};

function letStep(v) {
  return function (env) {
    return env.child([v.run(env)]);
  };
}

function ifStep(cond, then, orElse) {
  return function (env) {
    if (truthy(cond.run(env))) then(env);
    else orElse(env);
    return env;
  };
}

function doStep(run) {
  return function (env) {
    run(env);
    return env;
  };
}

/** An assignment or an action. */
Compiler.prototype.statement = function (s, scope) {
  var self = this;
  if (s.t === "assign") {
    var slot = this.slots.get(s.name);
    var ref = this.lookup(s.name, scope);
    // A state wins, even with a local of its name in reach (onChange: value = value): widgets did that before owl 9.
    if (!this.states.has(s.name) && ref !== null && ref.slot === undefined) fail("'" + s.name + "' is a let or a value given to the handler, not a state, so it can't be assigned", s.pos);
    if (slot === undefined || !this.states.has(s.name)) {
      fail(slot === undefined ? "unknown state '" + s.name + "'; declare it with: state " + s.name + " = ..." : "'" + s.name + "' isn't a state and can't be assigned", s.pos);
    }
    var call = s.value.t === "call" ? s.value : null;
    if (call && call.name === "run") {
      // result = run("..."): the output arrives later, when the command finishes.
      if (call.args.length !== 1 || call.named.length > 0) fail("run takes one command", call.pos);
      var command = this.ex(call.args[0], scope);
      this.listCommand(call.args[0], command, scope, "run(…)");
      this.guest = true;
      return function (env) {
        env.host.runInto(toStr(command.run(env)), slot);
      };
    }
    if (call && call.name === "post") return this.post(call, scope, slot);
    if (call && call.name === "shortcuts") {
      // s = shortcuts(key): they load off the main thread, and arrive in the state.
      if (call.args.length !== 1 || call.named.length > 0) fail("shortcuts takes an app's key", call.pos);
      this.since("shortcuts", call.pos);
      var key = this.ex(call.args[0], scope);
      this.commands.add("read an app's shortcuts (the actions its long-press menu offers)");
      return function (env) {
        env.host.shortcutsInto(toStr(key.run(env)), slot);
      };
    }
    var v = this.ex(s.value, scope);
    return function (env) {
      env.host.write(slot, v.run(env));
    };
  }
  if (s.t === "do") {
    var c = s.call;
    if (c.name === "post") return this.post(c, scope, null);
    if (c.name === "shortcuts") fail("shortcuts(...) puts an app's shortcuts into a state, when they've loaded: menuShortcuts = shortcuts(a.key)", c.pos);
    var arity = ACTIONS.get(c.name);
    if (!arity) fail("'" + c.name + "' isn't an action (" + Array.from(ACTIONS.keys()).join(", ") + ")", c.pos);
    if (c.args.length < arity[0] || c.args.length > arity[1]) fail(c.name + " takes " + arity[0] + "-" + arity[1] + " values", c.pos);
    var args = c.args.map(function (a) {
      return self.ex(a, scope);
    });
    var words = ACTION_WORDS.get(c.name);
    if (words && args[0].c && typeof args[0].v === "string") {
      var w = args[0].v;
      if (!words.words.has(w) && !(words.numbers && toDoubleOrNull(w) !== null)) fail(words.message, c.pos);
    }
    this.since(c.name, c.pos);
    if (c.name === "sound") this.webFile(c.args[0], scope, "sound");
    if ((c.name === "screen" || c.name === "close") && this.screenAction === null) this.screenAction = c.pos;
    if (c.name === "screen" && this.openScreen === null) this.openScreen = c.pos;
    // The reviewer sees what a widget would ask, as it sees a command.
    // Uninstalling and removing take apps away: the reviewer sees which entries a widget uses.
    if (c.name === "appAction") this.commands.add("act on an app from the drawer's menu: " + (args[0].c && typeof args[0].v === "string" ? args[0].v : "any of its entries"));
    if (c.name === "ask") this.commands.add(args[0].c && typeof args[0].v === "string" ? "ask the agent: " + args[0].v : "ask the agent something built from widget values");
    if (c.name === "run" || c.name === "terminal" || c.name === "app") {
      this.listCommand(c.args[0], args[0], scope, c.name + "(…)");
      // A tap on terminal(...) or app(...) without Linux offers to install it; run(...) would fail unseen.
      if (c.name === "run") this.guest = true;
    }
    var name = c.name;
    return function (env) {
      var vals = [];
      for (var i = 0; i < args.length; i++) vals.push(args[i].run(env));
      env.host.act(name, vals);
    };
  }
  throw new Error("not a single statement");
};

/** post(url, body, headers), or x = post(...) to get the answer into the state [slot]. */
Compiler.prototype.post = function (call, scope, slot) {
  if (call.args.length < 1 || call.args.length > 3 || call.named.length > 0) fail("post(\"https://...\", body, headers) takes a URL, optionally a body and a map of headers", call.pos);
  this.since("post", call.pos);
  var url = this.ex(call.args[0], scope);
  if (url.c && typeof url.v === "string" && !startsWith(url.v, "https://") && !startsWith(url.v, "http://")) fail("post takes an http:// or https:// URL", call.args[0].pos);
  this.listUrl("http POST", call.args[0], url, scope);
  var body = call.args.length > 1 ? this.ex(call.args[1], scope) : null;
  var headers = call.args.length > 2 ? this.ex(call.args[2], scope) : null;
  return function (env) {
    var target = url.run(env);
    // Like any action whose value hasn't loaded: a null URL sends nothing.
    if (target !== null) {
      var h = headers ? headers.run(env) : null;
      var hs = new Map();
      if (h instanceof OMap) {
        h.m.forEach(function (v, k) {
          hs.set(k, toStr(v));
        });
      }
      env.host.post(toStr(target), body ? body.run(env) : null, hs, slot);
    }
  };
};

/** Lists an http URL for review, by shape when the host is fixed and each value in it is enc(...) or a number. */
Compiler.prototype.listUrl = function (what, e, url, scope) {
  var self = this;
  var shapes;
  if (url.c && typeof url.v === "string") {
    shapes = [url.v];
  } else {
    shapes = this.shapes(e, scope, "enc");
    if (shapes !== null && !(shapes.length > 0 && shapes.every(function (s) {
      return FIXED_HOST.test(s);
    }))) shapes = null;
  }
  if (shapes === null) {
    this.commands.add(what + " (a URL built from widget values)");
    var w = this.urlWarning(e, scope);
    if (w) {
      var lc = lineCol(this.src, w[1]);
      this.warnings.add(lc[0] + ":" + lc[1] + ": " + w[0]);
    }
  } else {
    shapes.forEach(function (s) {
      self.commands.add(what + " " + s);
    });
  }
};

/** Why [e], an http URL, can't be listed for review, and where, with the fix. */
Compiler.prototype.urlWarning = function (e, s) {
  var self = this;
  var whole = false;
  function bad(p, top) {
    if (self.constText(p, s) !== null) return null;
    if (p.t === "interp") {
      for (var i = 0; i < p.parts.length; i++) {
        var b = bad(p.parts[i], false);
        if (b) return b;
      }
      return null;
    }
    if (p.t === "binary" && p.op === "+") return bad(p.a, false) || bad(p.b, false);
    if (p.t === "cond") return bad(p.a, top) || bad(p.b, top);
    if (p.t === "call" && (p.name === "enc" || NUMBERS.has(p.name))) return null;
    var ev = self.ex(p, s);
    if (ev.c && ev.v === null) return null;
    whole = top;
    return p;
  }
  var value = bad(e, true);
  if (value) {
    var code = this.snippet(value.pos);
    if (whole) {
      return ["this URL is all a value (" + code + "), so the store's review can't show where it goes: write it out here, " +
        "\"https://host/path?q=${enc(v)}\", with only its values from state or a source", value.pos];
    }
    var inText = (e.t === "interp" && e.parts.indexOf(value) >= 0) || e.t === "cond";
    var fix;
    if (value.t === "call" && value.name === "sh") fix = "enc(...) instead of sh(...): sh() is for commands";
    else if (value.t === "call" && value.name === "replace" && code.indexOf("%") >= 0) fix = "enc(...) around the value itself and drop the replace(...): enc() does the escaping";
    else if (inText) fix = "${enc(" + code + ")}";
    else fix = "enc(" + code + ")";
    return ["a value in this URL isn't put through enc(), so the store's review can't show where it goes: write " + fix +
      " (a number can go through int(n) or fixed(n, 4) instead; a path with / in it can't, so write its fixed parts out and enc() only the values between them)", value.pos];
  }
  return ["the server in this URL comes from a value: keep \"https://host/\" fixed text and put values after it", e.pos];
};

/** The code of the expression at [pos], as written: up to where it ends at its own depth. */
Compiler.prototype.snippet = function (pos) {
  var src = this.src;
  var depth = 0;
  var i = pos;
  while (i < src.length) {
    var c = src.charAt(i);
    if (c === "(" || c === "[" || c === "{") depth++;
    if (c === ")" || c === "]" || c === "}") {
      if (depth === 0) break;
      depth--;
    }
    if (depth === 0 && (c === "," || c === ";" || c === "\"" || c === "\n" || c === " " || c === "?" || c === ":")) break;
    i++;
  }
  var out = src.substring(pos, i);
  if (out === "") out = "value";
  return out.substring(0, 60);
};

// Expressions

Compiler.prototype.lookup = function (name, scope) {
  var s = scope;
  var depth = 0;
  while (s !== null) {
    for (var i = s.visible - 1; i >= 0; i--) if (s.names[i] === name) return { depth: depth, index: i };
    depth++;
    s = s.parent;
  }
  var slot = this.slots.get(name);
  return slot === undefined ? null : { slot: slot };
};

Compiler.prototype.ex = function (e, s) {
  if (++this.depth > MAX_NESTING) {
    this.depth = 0;
    throw new CompileError("too deeply nested", 0);
  }
  try {
    return this.ex1(e, s);
  } finally {
    if (this.depth > 0) this.depth--;
  }
};

Compiler.prototype.ex1 = function (e, s) {
  var self = this;
  switch (e.t) {
    case "lit":
      return evOf(e.v);
    case "name":
      return this.name(e, s);
    case "interp": {
      var parts = e.parts.map(function (p) {
        return self.ex(p, s);
      });
      // Values are trimmed (command output ends in newlines); the literal text around them isn't.
      var literal = e.parts.map(function (p) {
        return p.t === "lit" && typeof p.v === "string";
      });
      return this.fold(parts, function (env) {
        var out = "";
        for (var i = 0; i < parts.length; i++) {
          var v = parts[i].run(env);
          out += literal[i] ? toStr(v) : text(v);
        }
        return out;
      });
    }
    case "list": {
      var items = e.items.map(function (x) {
        return self.ex(x, s);
      });
      return this.fold(items, function (env) {
        var out = [];
        for (var i = 0; i < items.length; i++) out.push(items[i].run(env));
        return out;
      });
    }
    case "map": {
      var keys = e.entries.map(function (en) {
        return en[0];
      });
      var vals = e.entries.map(function (en) {
        return self.ex(en[1], s);
      });
      return this.fold(vals, function (env) {
        var m = new Map();
        for (var i = 0; i < keys.length; i++) m.set(keys[i], vals[i].run(env));
        return new OMap(m);
      });
    }
    case "unary": {
      var a = this.ex(e.e, s);
      if (e.op === "!") {
        return this.fold([a], function (env) {
          return !truthy(a.run(env));
        });
      }
      return this.fold([a], function (env) {
        var n = num(a.run(env));
        return n === null ? null : -n;
      });
    }
    case "binary": {
      var l = this.ex(e.a, s);
      var r = this.ex(e.b, s);
      if (e.op === "&&") {
        return this.fold([l, r], function (env) {
          var v = l.run(env);
          return !truthy(v) ? v : r.run(env);
        });
      }
      if (e.op === "||") {
        return this.fold([l, r], function (env) {
          var v = l.run(env);
          return truthy(v) ? v : r.run(env);
        });
      }
      if (e.op === "??") {
        return this.fold([l, r], function (env) {
          var v = l.run(env);
          return v !== null ? v : r.run(env);
        });
      }
      var op = OPERATORS[e.op];
      if (!op) throw new WidgetError("unknown operator " + e.op);
      return this.fold([l, r], function (env) {
        return op(l.run(env), r.run(env));
      });
    }
    case "cond": {
      var c = this.ex(e.c, s);
      var x = this.ex(e.a, s);
      var y = this.ex(e.b, s);
      if (c.c) return truthy(c.v) ? x : y;
      return evDyn(function (env) {
        return truthy(c.run(env)) ? x.run(env) : y.run(env);
      });
    }
    case "member": {
      var o = this.ex(e.e, s);
      var name = e.name;
      return this.fold([o], function (env) {
        return member(o.run(env), name);
      });
    }
    case "index": {
      var ob = this.ex(e.e, s);
      var ix = this.ex(e.index, s);
      return this.fold([ob, ix], function (env) {
        return index(ob.run(env), ix.run(env));
      });
    }
    case "call":
      return this.call(e, s);
    case "lambda": {
      var inner = new Scope(s, e.params);
      var body = this.ex(e.body, inner);
      var n = e.params.length;
      return evDyn(function (env) {
        return new Fn(n, function (args) {
          env.host.budget.tick();
          var slots = [];
          for (var i = 0; i < n; i++) slots.push(i < args.length && args[i] !== undefined ? args[i] : null);
          return body.run(new Env(env.host, env, slots));
        });
      });
    }
  }
  throw new Error("unknown expression " + e.t);
};

Compiler.prototype.name = function (e, s) {
  var ref = this.lookup(e.name, s);
  if (ref !== null) {
    if (ref.slot !== undefined) {
      var slot = ref.slot;
      return evDyn(function (env) {
        return env.host.read(slot);
      });
    }
    var depth = ref.depth;
    var index = ref.index;
    return evDyn(function (env) {
      return env.local(depth, index);
    });
  }
  if (e.name === "pi") return evOf(Math.PI);
  if (e.name === "transparent") return evOf(new Col(null, 0));
  if (THEME.has(e.name)) return evOf(new Col(e.name, GRAY));
  if (e.name === "time") {
    this.animated = true;
    return evDyn(function (env) {
      return env.host.time();
    });
  }
  // A widget's screen always ends above the navigation bar; only an app with edge (and a face) runs under it.
  if (e.name === "screenInset" && this.ast.kind !== "app" && !(this.isFace && this.inScreen !== true)) {
    fail("screenInset is for apps with edge: true and faces; a widget's screen ends above the navigation bar", e.pos);
  }
  // Only an app runs up to the top edge, with statusBar: false; a face and a widget's screen stay clear of the cutout.
  if (e.name === "screenTop" && this.ast.kind !== "app") {
    fail("screenTop is for apps with statusBar: false; a face and a widget's screen start below the camera", e.pos);
  }
  // Not reserved: widgets that already declare rows or cols keep their own.
  if (TILE.has(e.name) || e.name === LINUX) {
    this.since(e.name, e.pos);
    var n = e.name;
    return evDyn(function (env) {
      return env.host.tile(n);
    });
  }
  if (e.name === QUERY) {
    if (this.ast.kind !== "panel") fail("query is the prompt bar's text, which only a panel has", e.pos);
    this.since(QUERY, e.pos);
    return evDyn(function (env) {
      return env.host.tile(QUERY);
    });
  }
  if (ENUM_WORDS.has(e.name)) fail("'" + e.name + "' isn't a value here", e.pos);
  fail("unknown name '" + e.name + "'", e.pos);
};

/** Evaluates at compile time when every input is constant. */
Compiler.prototype.fold = function (inputs, f) {
  for (var i = 0; i < inputs.length; i++) if (!inputs[i].c) return evDyn(f);
  try {
    return evOf(f(this.constEnv));
  } catch (e) {
    return evDyn(f);
  }
};

Compiler.prototype.call = function (e, s) {
  var self = this;
  if (ACTIONS.has(e.name)) fail(e.name + "(...) is an action; use it in a handler like onTap", e.pos);
  if (e.name === "history" || e.name === "prev") fail(e.name + "(...) keeps samples over time, so it only works as: let x = " + e.name + "(...)", e.pos);
  if (e.name === "cmd" || e.name === "stream" || e.name === "http" || e.name === "file") fail(e.name + "(...) is a source: source x = " + e.name + "(\"...\")", e.pos);
  var b = BUILTINS.get(e.name);
  if (!b) fail("unknown function '" + e.name + "'", e.pos);
  this.since(e.name, e.pos);
  if (e.name === "fmtTime" && e.args.length > 2) this.since(FMT_TIME_ZONE, e.pos);
  if (e.name === "flatten" && e.args.length > 1) this.since(FLATTEN_DEPTH, e.pos);
  if ((e.name === "random" || (e.name === "shuffle" && e.args.length === 1)) && !this.chance) {
    fail(e.name === "random"
      ? "random() gives a new number each time it's read; set a state with it in a handler, like onTap: roll = random(1, 6), or use hash(seed, i) in a let"
      : "shuffle(list) shuffles anew each time it's read; give it a seed, shuffle(list, seed), with the seed a state set to random(1000000) in a handler", e.pos);
  }
  if (e.named.length > 0) fail(e.name + " takes no named arguments", e.named[0][1].pos);
  if (e.args.length < b.min || e.args.length > b.max) {
    fail(e.name + " takes " + (b.min === b.max ? String(b.min) : b.min + "-" + b.max) + " arguments, not " + e.args.length, e.pos);
  }
  var args = e.args.map(function (a) {
    return self.ex(a, s);
  });
  var impl = b.impl;
  var name = e.name;
  var run = function (env) {
    var host = env.host;
    host.budget.tick();
    var vals = new Array(args.length);
    for (var i = 0; i < args.length; i++) vals[i] = args[i].run(env);
    try {
      return impl(new Args(vals, host));
    } catch (x) {
      if (x instanceof WidgetError || x instanceof RangeError) throw x;
      throw new WidgetError(name + ": " + errorMessage(x));
    }
  };
  var allConst = args.every(function (a) {
    return a.c;
  });
  if (b.pure && allConst) {
    try {
      return evOf(run(this.constEnv));
    } catch (x) {
      fail(errorMessage(x) || "can't evaluate", e.pos);
    }
  }
  return evDyn(run);
};

/** Compiles [src]: the program, or the first error, as omalauncher stops at it. */
function compileProgram(src) {
  var ast = parseOwl(src);
  return new Compiler(ast, src).program();
}

// ---------------------------------------------------------------------------------------------
// Persisted values: `state ... persist` and `history(...) persist`, in omalauncher's file format
// {"v":1,"savedAt":<Unix seconds>,"values":{"name":value}}
// ---------------------------------------------------------------------------------------------

function persistedSlots(c) {
  var out = [];
  for (var i = 0; i < c.globals.length; i++) {
    var g = c.globals[i];
    if ((g.t === "state" && g.persist) || (g.t === "sampled" && g.persist)) out.push(i);
  }
  return out;
}

/** [values], one per slot of persistedSlots, as the file's text; values JSON can't hold are left out. */
function encodePersisted(c, values, nowSeconds) {
  var slots = persistedSlots(c);
  var fields = [];
  for (var k = 0; k < slots.length; k++) {
    var w = Json.write(values[k]);
    if (w !== null) fields.push(Json.write(c.globals[slots[k]].name) + ":" + w);
  }
  return "{\"v\":1,\"savedAt\":" + Math.floor(nowSeconds) + ",\"values\":{" + fields.join(",") + "}}";
}

/**
 * What to restore from [text], by slot. State comes back as saved. A history comes back trimmed to its
 * size, and only while it's younger than the fastest polling source takes to fill it.
 */
function decodePersisted(c, textIn, nowSeconds) {
  var out = new Map();
  var saved;
  try {
    saved = Json.parse(textIn);
  } catch (e) {
    return out;
  }
  if (!(saved instanceof OMap)) return out;
  var values = saved.get("values");
  if (!(values instanceof OMap)) return out;
  var at = saved.has("savedAt") ? num(saved.get("savedAt")) : null;
  var age = nowSeconds - (at === null ? 0 : at);
  var step = null;
  for (var i = 0; i < c.globals.length; i++) {
    var g = c.globals[i];
    if (g.t === "source" && g.kind !== "stream") step = step === null ? g.every : Math.min(step, g.every);
  }
  var slots = persistedSlots(c);
  for (var k = 0; k < slots.length; k++) {
    var gl = c.globals[slots[k]];
    if (!values.has(gl.name)) continue;
    var v = values.get(gl.name);
    if (gl.t === "state") {
      out.set(slots[k], v);
    } else if (gl.t === "sampled") {
      if (!Array.isArray(v)) continue;
      if (step === null || age < step * gl.keep) out.set(slots[k], v.length > gl.keep ? v.slice(v.length - gl.keep) : v);
    }
  }
  return out;
}

// ---------------------------------------------------------------------------------------------
// Sprites: rows of letters, one art pixel each, '.' and spaces empty; kept as runs along a row
// ---------------------------------------------------------------------------------------------

function parseSprite(rows) {
  var lines;
  if (Array.isArray(rows)) {
    lines = rows.map(text);
  } else if (typeof rows === "string") {
    lines = ktLines(rows).map(ktTrim);
    while (lines.length > 0 && lines[0] === "") lines.shift();
    while (lines.length > 0 && lines[lines.length - 1] === "") lines.pop();
  } else {
    lines = [];
  }
  var runs = [];
  var letters = "";
  for (var j = 0; j < lines.length; j++) {
    var line = lines[j];
    var i = 0;
    while (i < line.length) {
      var c = line.charAt(i);
      var k = i + 1;
      while (k < line.length && line.charAt(k) === c) k++;
      if (c !== "." && c !== " ") {
        runs.push(i, j, k - i);
        letters += c;
      }
      i = k;
    }
  }
  return { runs: runs, letters: letters, size: letters.length };
}

// ---------------------------------------------------------------------------------------------
// The program as plain data: what the file declares, for hosts, stores and tests
// ---------------------------------------------------------------------------------------------

function srcText(src, e) {
  if (!e) return null;
  return ktTrim(src.substring(e.from, e.to));
}

function lineOf(src, pos) {
  return lineCol(src, pos)[0];
}

function describeItems(items, src) {
  var out = [];
  for (var i = 0; i < items.length; i++) {
    var it = items[i];
    if (it.t === "node") {
      var props = {};
      it.body.props.forEach(function (p) {
        setField(props, p.name, srcText(src, p.value));
      });
      var handlers = {};
      it.body.handlers.forEach(function (h) {
        setField(handlers, h.name, h.code);
      });
      var anims = {};
      it.body.animations.forEach(function (a) {
        setField(anims, a.name, srcText(src, a.value));
      });
      out.push({ node: it.type, line: lineOf(src, it.pos), props: props, handlers: handlers, animations: anims, children: describeItems(it.body.items, src) });
    } else if (it.t === "if") {
      out.push({ if: srcText(src, it.cond), line: lineOf(src, it.pos), then: describeItems(it.then.items, src), else: it.orElse ? describeItems(it.orElse.items, src) : [] });
    } else if (it.t === "for") {
      out.push({ for: it.name, index: it.index, in: srcText(src, it.list), key: it.key ? srcText(src, it.key) : null, line: lineOf(src, it.pos), body: describeItems(it.body.items, src) });
    } else if (it.t === "let") {
      out.push({ let: it.name, value: srcText(src, it.value), line: lineOf(src, it.pos) });
    } else if (it.t === "call") {
      var named = {};
      it.call.named.forEach(function (n) {
        setField(named, n[0], srcText(src, n[1]));
      });
      out.push({
        draw: it.call.name, line: lineOf(src, it.pos),
        args: it.call.args.map(function (a) {
          return srcText(src, a);
        }),
        named: named, body: it.body ? describeItems(it.body.items, src) : null,
      });
    }
  }
  return out;
}

function sniffMime(b64) {
  if (startsWith(b64, "iVBORw0KGgo")) return "image/png";
  if (startsWith(b64, "/9j/")) return "image/jpeg";
  if (startsWith(b64, "R0lGOD")) return "image/gif";
  if (startsWith(b64, "UklGR")) return "image/webp";
  if (startsWith(b64, "PHN2Zy") || startsWith(b64, "PD94bW")) return "image/svg+xml";
  if (startsWith(b64, "AAEAAA")) return "font/ttf";
  if (startsWith(b64, "T1RUTw")) return "font/otf";
  if (startsWith(b64, "d09GMg")) return "font/woff2";
  if (startsWith(b64, "d09GRg")) return "font/woff";
  if (startsWith(b64, "SUQz") || startsWith(b64, "//u") || startsWith(b64, "//s")) return "audio/mpeg";
  if (startsWith(b64, "T2dnUw")) return "audio/ogg";
  return "application/octet-stream";
}

function plainConst(v) {
  if (v instanceof Col) return v.theme !== null ? v.theme : argbString(v.argb);
  if (Array.isArray(v)) return v.map(plainConst);
  if (v instanceof OMap) {
    var o = {};
    v.m.forEach(function (x, k) {
      setField(o, k, plainConst(x));
    });
    return o;
  }
  if (v instanceof Gradient || v instanceof Fn) return null;
  return v;
}

function makeProgram(r, ast, src, fileName) {
  var p = {
    kind: r.kind,
    name: r.name,
    fileName: fileName === undefined ? null : fileName,
    level: r.level,
    owl: r.level,
    meta: {},
    size: r.size,
    minSize: r.minSize,
    page: r.page,
    order: r.order,
    padding: r.padding,
    isFace: r.isFace,
    edge: !!r.edge,
    icon: r.icon || null,
    iconImage: r.iconImage || null,
    hasScreen: r.kind !== "app" && r.kind !== "panel" && r.screen !== null,
    sources: [],
    states: [],
    lets: [],
    assets: {},
    components: [],
    requires: {},
    triggers: [],
    props: {},
    tree: [],
    screenTree: null,
    screenTitle: null,
    commands: r.commands,
    warnings: r.warnings,
    programs: r.programs,
    needsLinux: r.needsLinux,
    animated: r.animated,
    terminal: r.terminal,
    nodeCount: r.nodeCount,
  };
  r.meta.forEach(function (v, k) {
    setField(p.meta, k, plainConst(v));
  });
  r.requires.forEach(function (v, k) {
    setField(p.requires, k, v.slice());
  });
  r.globals.forEach(function (g) {
    var d = g.decl;
    if (g.t === "source") {
      var e = d.expr;
      var argExpr = e.t === "call" && e.args.length > 0 ? e.args[0] : null;
      p.sources.push({
        name: g.name, kind: g.kind, every: g.every, interval: g.every, json: g.json, status: g.status, timeout: g.timeout,
        optional: g.optional, arg: srcText(src, argExpr), headers: e.t === "call" && e.args.length > 1 ? srcText(src, e.args[1]) : null,
        line: lineOf(src, d.pos),
      });
    } else if (g.t === "state") {
      p.states.push({ name: g.name, init: srcText(src, d.init), persist: g.persist, line: lineOf(src, d.pos) });
    } else if (g.t === "let" || g.t === "sampled") {
      var kindName = g.t === "let" ? "let" : g.prev ? "prev" : "history";
      p.lets.push({
        name: g.name, kind: kindName, value: srcText(src, d.value),
        of: g.t === "sampled" ? srcText(src, d.value.args[0]) : null, keep: g.t === "sampled" ? g.keep : null,
        persist: !!g.persist, line: lineOf(src, d.pos),
      });
    } else if (g.t === "asset") {
      setField(p.assets, g.name, { base64: g.base64, bytes: g.bytes, mime: sniffMime(g.base64) });
    }
  });
  r.components.forEach(function (c, name) {
    p.components.push({
      name: name,
      params: c.decl.params.map(function (pp) {
        return { name: pp[0], default: pp[1] ? srcText(src, pp[1]) : null };
      }),
      line: lineOf(src, c.decl.pos),
    });
  });
  r.triggers.forEach(function (t) {
    p.triggers.push({
      kind: t.kind, first: t.first, every: t.kind === "every" ? t.expr.v : null,
      expr: srcText(src, t.decl.expr), code: t.decl.code, line: lineOf(src, t.pos),
    });
  });
  var body = ast.body;
  var props = {};
  body.props.forEach(function (pr) {
    setField(props, pr.name, srcText(src, pr.value));
  });
  body.handlers.forEach(function (h) {
    setField(props, h.name, h.code);
  });
  p.props = props;
  var screens = body.items.filter(function (it) {
    return it.t === "node" && it.type === "screen";
  });
  p.tree = describeItems(body.items.filter(function (it) {
    return screens.indexOf(it) < 0;
  }), src);
  if (screens.length > 0 && r.kind !== "app") {
    p.screenTree = describeItems(screens[0].body.items, src);
    var st = screens[0].body.props.filter(function (pr) {
      return pr.name === "title";
    });
    p.screenTitle = st.length > 0 ? srcText(src, st[0].value) : null;
  }
  Object.defineProperty(p, "_c", { value: r, enumerable: false });
  Object.defineProperty(p, "_src", { value: src, enumerable: false });
  return p;
}

/**
 * Compiles OWL source. Returns {ok, program, errors: [{line, col, message, pos, formatted}], warnings, kind}.
 * Like omalauncher it stops at the first error, so errors has at most one entry.
 */
function compile(source, fileName) {
  var src = String(source === undefined || source === null ? "" : source);
  try {
    var ast = parseOwl(src);
    var r = new Compiler(ast, src).program();
    var program = makeProgram(r, ast, src, fileName);
    return { ok: true, program: program, errors: [], warnings: program.warnings, kind: program.kind };
  } catch (e) {
    var ce = e;
    if (e instanceof RangeError) ce = new CompileError("too deeply nested", 0);
    if (ce instanceof CompileError) {
      var lc = lineCol(src, ce.pos);
      return {
        ok: false, program: null, warnings: [], kind: kindOf(src),
        errors: [{ line: lc[0], col: lc[1], message: ce.message, pos: ce.pos, formatted: formatError(src, ce.message, ce.pos) }],
      };
    }
    return {
      ok: false, program: null, warnings: [], kind: kindOf(src),
      errors: [{ line: 1, col: 1, message: "internal error: " + errorMessage(e), pos: 0, formatted: "1:1: internal error: " + errorMessage(e), internal: true }],
    };
  }
}

// ---------------------------------------------------------------------------------------------
// The runtime: one running widget, face or app, driven by a host (the renderer and the OS side)
// ---------------------------------------------------------------------------------------------

var MAX_OPS = 2000;
var MAX_TRIGGER_RUNS = 10;
var MAX_SPRITES = 64;

/** Props as the renderer gets them: how each is converted from a value. */
var PROP_OUT = {
  width: "num", height: "num", size: "num", fill: "fill", weight: "num", padding: "padding", background: "paint",
  border: "num", borderColor: "color", radius: "num", opacity: "num", rotation: "num", scale: "num", offset: "pair",
  clip: "bool", visible: "bool", frost: "num",
  gap: "num", align: "str", justify: "str", scroll: "bool", wrap: "bool", columns: "num",
  text: "text", style: "str", color: "color", fontSize: "size", bold: "bool", italic: "bool", font: "str",
  maxLines: "lines", spans: "spans", fontWeight: "weight", letterSpacing: "size",
  src: "str", fit: "str", tint: "color", value: "num", max: "num", min: "num", track: "color",
  thickness: "num", start: "num", sweep: "num", values: "nums", area: "area",
  code: "str", uniforms: "uniforms", fallback: "color", command: "str",
  step: "num", live: "bool", placeholder: "str", clear: "bool", focus: "bool", underline: "bool", position: "str",
};

function numOut(v) {
  var n = num(v);
  return n === null || !isFinite(n) ? null : n;
}

function Instance(program, host) {
  if (!program || !program._c) throw new Error("createInstance needs a compiled program: compile(text).program");
  var c = program._c;
  this.program = program;
  this.c = c;
  this.h = host || {};
  this.budget = new Budget();
  // gen counts changes to what the widget holds; tgen counts frames of the animation clock.
  this.gen = 0;
  this.tgen = 0;
  this.colorCache = new Map();
  this.root = rootEnv(this);
  var n = c.globals.length;
  this.values = new Array(n);
  this.letGen = new Array(n);
  this.letTGen = new Array(n);
  this.letVal = new Array(n);
  this.env = {
    cols: null, rows: null, tileWidth: null, tileHeight: null, screenWidth: null, screenHeight: null,
    screenInset: 0, screenTop: 0, corners: 1, linux: true, time: 0, query: "",
  };
  this.foreground = false;
  this.active = true;
  this.reported = new Set();
  this.handlerTables = { main: new Map(), screen: new Map() };
  this.canvasTables = { main: new Map(), screen: new Map() };
  this.canvasSizes = new Map();
  this.seen = new Array(c.triggers.length);
  this.everyNext = new Array(c.triggers.length);
  this.runWindow = new Array(c.triggers.length);
  this.runCount = new Array(c.triggers.length);
  for (var t = 0; t < c.triggers.length; t++) {
    this.runWindow[t] = -Infinity;
    this.runCount[t] = 0;
  }
  this.lastSample = new Map();
  this.clockMarks = new Map();
  this.sprites = new Map();
  this.started = false;
  this.stopped = false;
  this.inTrigger = false;
  this.settling = false;
  this.depth = 0;
  this.dirty = false;
  this.tickNow = null;
  this.lastTick = null;
  this.persisted_ = persistedSlots(c);
  var i;
  for (i = 0; i < n; i++) {
    var g = c.globals[i];
    if (g.t === "sampled") this.values[i] = g.prev ? null : [];
    else if (g.t === "asset") this.values[i] = "asset:" + g.name;
    else this.values[i] = null;
  }
  // State starts from its first value; it may read sources, which are still null here.
  for (i = 0; i < n; i++) {
    if (c.globals[i].t === "state") this.values[i] = this.evalSafe(c.globals[i].init, this.root, c.globals[i].name);
  }
  this.restore();
  this.lastSavedKey = this.persistKey();
  this.lastSourcesKey = JSON.stringify(this.computeSources());
  this.dirty = false;
}

// What compiled code needs from the instance.

Instance.prototype.read = function (slot) {
  var g = this.c.globals[slot];
  if (g.t === "let") {
    if (this.letGen[slot] !== this.gen || (g.timeDep && this.letTGen[slot] !== this.tgen)) {
      this.letGen[slot] = this.gen;
      this.letTGen[slot] = this.tgen;
      this.letVal[slot] = this.evalSafe(g.value, this.root, g.name);
    }
    return this.letVal[slot];
  }
  var v = this.values[slot];
  return v === undefined ? null : v;
};

Instance.prototype.write = function (slot, v) {
  if (v === undefined) v = null;
  if (veq(this.values[slot], v)) return;
  this.values[slot] = v;
  this.gen++;
  this.dirty = true;
};

/** A theme color's ARGB from host.color(name), asked once per render or draw pass. */
Instance.prototype.theme = function (name) {
  if (this.colorCache.has(name)) return this.colorCache.get(name);
  var c = null;
  if (this.h.color) {
    try {
      c = hostArgb(this.h.color(name));
    } catch (e) {
      c = null;
    }
  }
  this.colorCache.set(name, c);
  return c;
};

Instance.prototype.time = function () {
  var t = this.env.time;
  return typeof t === "number" ? t : 0;
};

Instance.prototype.tile = function (name) {
  var env = this.env;
  if (name === "query") return typeof env.query === "string" ? env.query : "";
  if (name === "linux") return !!env.linux;
  if (name === "corners") return typeof env.corners === "number" ? env.corners : 1;
  var v = env[name];
  if ((name === "screenInset" || name === "screenTop") && (v === null || v === undefined)) v = 0;
  if (typeof v !== "number") return null;
  return v !== v ? 0 : Math.round(v) + 0;
};

Instance.prototype.nowSeconds = function () {
  if (this.tickNow !== null) return this.tickNow;
  if (typeof this.h.now === "function") {
    var n = Number(this.h.now());
    if (isFinite(n)) return n;
  }
  if (this.lastTick !== null) return this.lastTick;
  return Date.now() / 1000;
};

Instance.prototype.random = function () {
  return typeof this.h.random === "function" ? Number(this.h.random()) : Math.random();
};

/** A problem at run time, to the host once per distinct message (at most 50); never thrown. */
Instance.prototype.report = function (message) {
  if (this.reported.has(message) || this.reported.size >= 50) return;
  this.reported.add(message);
  if (this.h.error) {
    try {
      this.h.error(message);
    } catch (e) {
      // the host's own problem
    }
  }
};

/** Evaluates [ev], turning errors into null plus a report: a broken binding never takes the shell down. */
Instance.prototype.evalSafe = function (ev, env, where) {
  if (ev.c) return ev.v;
  var b = this.budget;
  if (b.depth++ === 0) b.steps = 0;
  try {
    var v = ev.f(env);
    return v === undefined ? null : v;
  } catch (e) {
    this.report(where + ": " + (e instanceof RangeError ? "too deeply nested" : errorMessage(e)));
    return null;
  } finally {
    b.depth--;
  }
};

function actionArg(v) {
  if (v === null || typeof v === "number" || typeof v === "boolean" || typeof v === "string") return v;
  return toStr(v);
}

/**
 * Forwards an action to host.action(name, args, callback, info); the callback is safe to call once, at any
 * time. info: {trigger, foreground, wantsResult}; wantsResult is set when the callback's result goes into
 * a state (x = run(...), x = post(...)).
 */
Instance.prototype.forward = function (name, args, cb, wantsResult) {
  var self = this;
  if (!this.h.action) return;
  var called = false;
  var callback = function (result) {
    if (called || self.stopped) return;
    called = true;
    self.enter();
    try {
      if (cb) cb(result);
    } catch (e) {
      self.report(name + ": " + errorMessage(e));
    } finally {
      self.leave();
    }
  };
  try {
    this.h.action(name, args, callback, { trigger: this.inTrigger, foreground: this.foreground, wantsResult: !!wantsResult });
  } catch (e) {
    this.report(name + ": " + errorMessage(e));
  }
};

/** Re-run this widget's sources now: host.action("refresh", []). */
Instance.prototype.requestRefresh = function () {
  this.forward("refresh", [], null);
};

Instance.prototype.act = function (name, args) {
  var self = this;
  if (name === "refresh") {
    this.requestRefresh();
    return;
  }
  if (name === "screen" || name === "close") {
    this.forward(name, [], null);
    return;
  }
  if (name === "sound") {
    var src = args.length > 0 ? args[0] : null;
    if (src === null) return;
    var s = toStr(src);
    if (s !== "stop" && this.inTrigger && !this.foreground) {
      this.report("sound(...) in a trigger plays only while the app or screen is open");
      return;
    }
    this.forward("sound", [s], null);
    return;
  }
  // An agent or an app opening on its own, over whatever the user is doing: only while it's open.
  if ((name === "ask" || name === "open") && this.inTrigger && !this.foreground) {
    this.report(name + "(...) in a trigger works only while the app or screen is open");
    return;
  }
  // A value still loading (…) would otherwise open, copy or run the text "null".
  if (args.length > 0 && args[0] === null) return;
  this.forward(name, args.map(actionArg), function () {
    // Anything the action changed shows up without waiting for the next interval.
    self.requestRefresh();
  });
};

function commandFailure(code, err) {
  return "exit " + code + ": " + ktLines(String(err)).slice(0, 3).join(" / ");
}

function httpFailure(code, err) {
  return (code > 0 ? "HTTP " + code : "request failed") + ": " + err;
}

/** x = run("..."): host.action("run", [command], cb); cb(result) puts its output into the state. */
Instance.prototype.runInto = function (command, slot) {
  var self = this;
  this.forward("run", [command], function (r) {
    if (r === null || r === undefined || r === false) {
      self.report("run: the command couldn't start");
      return;
    }
    var out = typeof r === "string" ? r : r.out === null || r.out === undefined ? "" : String(r.out);
    var err = typeof r === "string" ? "" : r.err === null || r.err === undefined ? "" : String(r.err);
    var code = typeof r === "string" ? 0 : Number(r.code === undefined || r.code === null ? 0 : r.code);
    if (code !== 0 && !isBlank(err)) self.report("run: " + commandFailure(code, err));
    self.write(slot, out);
    self.requestRefresh();
  }, true);
};

/**
 * s = shortcuts(key): host.action("shortcuts", [key], cb); cb(list) puts the app's shortcuts, each {key, name, icon},
 * into the state. A host without shortcuts answers with nothing, and the state gets an empty list.
 */
Instance.prototype.shortcutsInto = function (key, slot) {
  var self = this;
  if (!this.h.action) {
    this.write(slot, []);
    return;
  }
  this.forward("shortcuts", [key], function (r) {
    self.write(slot, Array.isArray(r) ? capped(r.map(fromPlain)) : []);
    self.requestRefresh();
  }, true);
};

/** post(url, body, headers): host.action("post", [url, bodyText, headers], cb); cb({code, out}) answers it. */
Instance.prototype.post = function (url, body, headers, slot) {
  var self = this;
  // A map or list goes as JSON, anything else as its text.
  var json = body instanceof OMap || Array.isArray(body) ? Json.write(body) : null;
  var payload = json !== null ? json : body === null ? "" : toStr(body);
  var hs = {};
  var typed = false;
  headers.forEach(function (v, k) {
    setField(hs, k, v);
    if (k.toLowerCase() === "content-type") typed = true;
  });
  if (json !== null && !typed) hs["Content-Type"] = "application/json";
  this.forward("post", [url, payload, hs], function (r) {
    var code = -1;
    var out = "";
    var err = "";
    if (typeof r === "string") {
      code = 200;
      out = r;
    } else if (r && typeof r === "object") {
      code = Number(r.code === undefined || r.code === null ? -1 : r.code);
      out = r.out === null || r.out === undefined ? "" : String(r.out);
      err = r.err === null || r.err === undefined ? "" : String(r.err);
    }
    var ok = code >= 200 && code <= 299;
    // x = post(...) gets the answer and handles it.
    if (!ok && slot === null) self.report("post: " + httpFailure(code, err));
    if (slot !== null) self.write(slot, omap(["code", code, "ok", ok, "out", out === "" ? null : Json.parseOrText(out)]));
    // A refusal changed nothing: a sign-in polled until it's approved mustn't fetch everything again.
    if (ok) self.requestRefresh();
  }, slot !== null);
};

// Entry points run inside enter()/leave(): triggers, sources and saving settle once at the end.

Instance.prototype.enter = function () {
  this.depth++;
  if (!this.started) {
    // Starting: clock sources take their first value, and triggers see what they watch as it is
    // (a `when` already true runs), before whatever this entry changes.
    this.started = true;
    this.updateClocks(this.nowSeconds());
    var was = this.settling;
    this.settling = true;
    try {
      this.processTriggers();
    } finally {
      this.settling = was;
    }
  }
};

Instance.prototype.leave = function (light) {
  if (--this.depth === 0) this.settle(light);
};

Instance.prototype.settle = function (light) {
  if (this.settling || this.stopped) return;
  this.settling = true;
  try {
    this.processTriggers();
    if (!light) {
      this.checkSources();
      this.checkSave();
    }
  } finally {
    this.settling = false;
  }
  if (this.dirty) {
    this.dirty = false;
    if (this.h.changed) {
      try {
        this.h.changed();
      } catch (e) {
        // the host's own problem
      }
    }
  }
};

/** Starts triggers and clock sources; the first mutating call starts the instance too. */
Instance.prototype.start = function () {
  if (this.stopped) return;
  this.enter();
  this.leave();
};

/** Stops: saves what persists, and ignores callbacks from now on. */
Instance.prototype.stop = function () {
  if (this.stopped) return;
  this.checkSave(true);
  this.stopped = true;
};

// Triggers

Instance.prototype.fire = function (i, t, values) {
  var nowMs = typeof this.h.now === "function" ? this.nowSeconds() * 1000 : Date.now();
  if (nowMs - this.runWindow[i] > 1000) {
    this.runWindow[i] = nowMs;
    this.runCount[i] = 0;
  }
  this.runCount[i]++;
  if (this.runCount[i] > MAX_TRIGGER_RUNS) {
    if (this.runCount[i] === MAX_TRIGGER_RUNS + 1) this.report(t.kind + " ran over " + MAX_TRIGGER_RUNS + " times in a second; does it change what it watches?");
    return false;
  }
  this.inTrigger = true;
  try {
    t.action.run(this.root, values);
  } finally {
    this.inTrigger = false;
  }
  return true;
};

/** at, when and on: each looks at what it watches after every change, until nothing more fires. */
Instance.prototype.processTriggers = function () {
  var ts = this.c.triggers;
  if (ts.length === 0 || !this.started) return;
  for (var pass = 0; pass < 32; pass++) {
    var fired = false;
    for (var i = 0; i < ts.length; i++) {
      var t = ts[i];
      if (t.kind === "at") {
        var at = num(this.evalSafe(t.expr, this.root, "at"));
        if (at === null || !(at > 0)) continue;
        if (this.seen[i] !== undefined && veq(this.seen[i], at)) continue;
        if (this.nowSeconds() < at) continue;
        this.seen[i] = at;
        if (this.fire(i, t, [])) fired = true;
      } else if (t.kind === "when") {
        var now = truthy(this.evalSafe(t.expr, this.root, "when"));
        var was = this.seen[i] !== undefined ? this.seen[i] : false;
        this.seen[i] = now;
        if (now && !was && this.fire(i, t, [])) fired = true;
      } else if (t.kind === "on") {
        var v = this.evalSafe(t.expr, this.root, "on");
        // Null is "still loading": neither a change nor something to compare with.
        if (v === null) continue;
        var old = this.seen[i];
        this.seen[i] = v;
        if (old !== undefined && !veq(old, v)) {
          if (this.fire(i, t, [v, old])) fired = true;
        } else if (old === undefined && t.first) {
          if (this.fire(i, t, [v, null])) fired = true;
        }
      }
    }
    if (!fired) break;
  }
};

/** Clock sources tick on their interval's boundaries, as omalauncher's do, while the instance is active. */
Instance.prototype.updateClocks = function (now) {
  if (!this.active) return;
  var gl = this.c.globals;
  for (var i = 0; i < gl.length; i++) {
    var g = gl[i];
    if (g.t !== "source" || g.kind !== "clock") continue;
    var mark = Math.floor(now / g.every);
    if (this.clockMarks.get(i) === mark) continue;
    this.clockMarks.set(i, mark);
    this.write(i, Math.floor(now));
    this.sample();
  }
};

/**
 * Runs what time drives: clock sources, `every` triggers and `at` triggers. Call it at least once a
 * second while the widget shows (nextDue(now) says when it's next needed).
 */
Instance.prototype.tick = function (now) {
  if (this.stopped) return;
  var t = now === undefined || now === null ? this.nowSeconds() : Number(now);
  this.tickNow = t;
  this.lastTick = t;
  try {
    this.enter();
    try {
      this.updateClocks(t);
      var ts = this.c.triggers;
      for (var i = 0; i < ts.length; i++) {
        if (ts[i].kind !== "every") continue;
        if (!this.active) {
          this.everyNext[i] = undefined;
          continue;
        }
        var interval = Math.max(ts[i].expr.v, 1);
        if (this.everyNext[i] === undefined) {
          this.everyNext[i] = t + interval;
        } else if (t >= this.everyNext[i]) {
          this.everyNext[i] = t + interval;
          this.fire(i, ts[i], []);
        }
      }
    } finally {
      this.leave();
    }
  } finally {
    this.tickNow = null;
  }
};

/** Seconds until tick() is next needed (a clock boundary, an every or an at), or null when nothing waits on time. */
Instance.prototype.nextDue = function (now) {
  var t = now === undefined || now === null ? this.nowSeconds() : Number(now);
  var best = null;
  function take(s) {
    if (s < 0) s = 0;
    if (best === null || s < best) best = s;
  }
  var gl = this.c.globals;
  var i;
  if (this.active) {
    for (i = 0; i < gl.length; i++) {
      if (gl[i].t === "source" && gl[i].kind === "clock") {
        var e = gl[i].every;
        take((Math.floor(t / e) + 1) * e - t);
      }
    }
  }
  var ts = this.c.triggers;
  for (i = 0; i < ts.length; i++) {
    if (ts[i].kind === "every" && this.active) {
      take(this.everyNext[i] === undefined ? 0 : this.everyNext[i] - t);
    } else if (ts[i].kind === "at") {
      var at = num(this.evalSafe(ts[i].expr, this.root, "at"));
      if (at !== null && at > 0 && !(this.seen[i] !== undefined && veq(this.seen[i], at))) take(at - t);
    }
  }
  return best;
};

// Sources

Instance.prototype.computeSources = function () {
  var out = [];
  var gl = this.c.globals;
  for (var i = 0; i < gl.length; i++) {
    var g = gl[i];
    if (g.t !== "source") continue;
    var arg = null;
    var paused = false;
    if (g.arg) {
      var v = g.arg.c ? g.arg.v : this.evalSafe(g.arg, this.root, g.name);
      // A null command, URL or path pauses the source, keeping its value, until it's something again.
      if (v === null) paused = true;
      arg = v === null ? null : toStr(v);
    }
    var waiting = g.optional && !this.env.linux;
    var e = {
      name: g.name, kind: g.kind, every: g.every, timeout: g.timeout, json: g.json, status: g.status,
      optional: g.optional, paused: paused, waitingForLinux: waiting, internal: g.kind === "clock",
      active: this.active && !paused && !waiting, arg: arg,
    };
    if (g.kind === "cmd" || g.kind === "stream") e.command = arg;
    else if (g.kind === "file") e.path = arg;
    else if (g.kind === "http") {
      e.url = arg;
      var hs = {};
      if (g.headers) {
        var h = this.evalSafe(g.headers, this.root, g.name);
        if (h instanceof OMap) {
          h.m.forEach(function (x, k) {
            setField(hs, k, toStr(x));
          });
        }
      }
      e.headers = hs;
    }
    out.push(e);
  }
  return out;
};

/** The sources, with their commands, URLs and paths as they are now: what the host runs, and how often. */
Instance.prototype.sources = function () {
  return this.computeSources();
};

Instance.prototype.checkSources = function () {
  var list = this.computeSources();
  var key = JSON.stringify(list);
  if (key === this.lastSourcesKey) return;
  this.lastSourcesKey = key;
  if (this.h.sourcesChanged) {
    try {
      this.h.sourcesChanged(list);
    } catch (e) {
      // the host's own problem
    }
  }
};

Instance.prototype.sourceSlot = function (name) {
  var gl = this.c.globals;
  for (var i = 0; i < gl.length; i++) if (gl[i].t === "source" && gl[i].name === name) return i;
  return -1;
};

/** history(x, n) and prev(x) take a sample whenever any source updates. */
Instance.prototype.sample = function () {
  var gl = this.c.globals;
  for (var i = 0; i < gl.length; i++) {
    var g = gl[i];
    if (g.t !== "sampled") continue;
    var v = this.evalSafe(g.of, this.root, g.name);
    if (v === null) continue;
    if (g.prev) {
      var has = this.lastSample.has(i);
      var last = has ? this.lastSample.get(i) : null;
      if (!has || !veq(last, v)) {
        this.write(i, last);
        this.lastSample.set(i, v);
      }
    } else {
      var list = Array.isArray(this.values[i]) ? this.values[i] : [];
      var next = list.concat([v]);
      if (next.length > g.keep) next = next.slice(next.length - g.keep);
      this.write(i, next);
    }
  }
};

Instance.prototype.textValue = function (g, raw) {
  if (typeof raw === "string") return g.json ? Json.parseOrText(raw) : raw;
  return fromPlain(raw);
};

/**
 * A source's new value: raw text (stdout, a response body, a stream's line, a file's contents) that is
 * parsed as the source says (json), or data already parsed; for clock a number; for android.* plain data.
 * A `status` source given text gets {out, err: "", code: 0, ok: true}.
 */
Instance.prototype.setSource = function (name, value) {
  if (this.stopped) return false;
  var slot = this.sourceSlot(name);
  if (slot < 0) {
    this.report("no source '" + name + "'");
    return false;
  }
  var g = this.c.globals[slot];
  this.enter();
  try {
    var v;
    if (value === undefined || value === null) v = null;
    else if (g.kind === "clock") v = num(fromPlain(value));
    else if (startsWith(g.kind, "android.")) v = fromPlain(value);
    else if (g.status) {
      v = omap(["out", this.textValue(g, value), "err", "", "code", 0, "ok", true]);
    } else v = this.textValue(g, value);
    this.write(slot, v);
    this.sample();
  } finally {
    this.leave();
  }
  return true;
};

/**
 * A cmd or http source's result, {out, err, code, timedOut} (code: exit code, or the HTTP status, -1 when
 * the request failed), or {error: "message"} when it couldn't run at all (the value is kept). Returns
 * whether it counts as fetched: a failed http fetch is retried after 30 s, not at its interval.
 */
Instance.prototype.setSourceResult = function (name, r) {
  if (this.stopped) return false;
  var slot = this.sourceSlot(name);
  if (slot < 0) {
    this.report("no source '" + name + "'");
    return false;
  }
  var g = this.c.globals[slot];
  var http = g.kind === "http";
  if (!r || typeof r !== "object" || r.error !== undefined) {
    this.report(g.name + ": " + (r && r.error !== undefined ? String(r.error) : "no result"));
    return !http;
  }
  var out = r.out === null || r.out === undefined ? "" : String(r.out);
  var err = r.err === null || r.err === undefined ? "" : String(r.err);
  var code = Number(r.code === undefined || r.code === null ? 0 : r.code);
  var ok = http ? code >= 200 && code <= 299 : code === 0;
  this.enter();
  try {
    var parsed = g.json ? Json.parseOrText(out) : out;
    var v;
    if (g.status) {
      v = omap(["out", parsed, "err", err, "code", code, "ok", ok]);
    } else {
      if (http) {
        if (!ok) this.report(g.name + ": " + httpFailure(code, err));
      } else if (r.timedOut) {
        this.report(g.name + ": timed out after " + g.timeout + "s; add `timeout 30s` to the source if it needs longer");
      } else if (code !== 0 && !isBlank(err)) {
        this.report(g.name + ": " + commandFailure(code, err));
      }
      v = parsed;
    }
    this.write(slot, v);
    this.sample();
  } finally {
    this.leave();
  }
  return !http || ok;
};

/**
 * The host's side of the world: cols, rows, tileWidth, tileHeight, screenWidth, screenHeight, screenInset,
 * screenTop and corners (numbers, or null while unknown), query (a panel's prompt bar text), linux (Linux is installed and running), time (seconds of
 * the animation clock, for widgets with program.animated), foreground (the app or screen shows) and
 * active (the page is live: sources and every triggers run).
 */
Instance.prototype.setEnv = function (name, value) {
  if (this.stopped) return false;
  var env = this.env;
  if (name === "foreground") {
    this.foreground = !!value;
    return true;
  }
  if (name === "active") {
    if (this.active === !!value) return true;
    this.enter();
    try {
      this.active = !!value;
      this.dirty = true;
    } finally {
      this.leave();
    }
    return true;
  }
  if (name === "linux") {
    var on = value === undefined ? true : !!value;
    if (env.linux === on) return true;
    this.enter();
    try {
      env.linux = on;
      this.gen++;
      this.dirty = true;
      // Optional sources wait for Linux without a value; the widget reads `linux` to say why.
      if (!on) {
        var gl = this.c.globals;
        for (var i = 0; i < gl.length; i++) if (gl[i].t === "source" && gl[i].optional) this.write(i, null);
      }
    } finally {
      this.leave();
    }
    return true;
  }
  // A panel's query: the prompt bar's text, as typed.
  if (name === "query") {
    var q = value === undefined || value === null ? "" : String(value);
    if (env.query === q) return true;
    this.enter();
    try {
      env.query = q;
      this.gen++;
      this.dirty = true;
    } finally {
      this.leave();
    }
    return true;
  }
  if (["cols", "rows", "tileWidth", "tileHeight", "screenWidth", "screenHeight", "screenInset", "screenTop", "corners", "time"].indexOf(name) < 0) {
    this.report("setEnv: unknown name '" + name + "'");
    return false;
  }
  var v = value === undefined || value === null ? null : Number(value);
  if (v !== null && v !== v) v = null;
  if (env[name] === v) return true;
  this.enter();
  try {
    env[name] = v;
    if (name === "time") this.tgen++;
    else this.gen++;
    this.dirty = true;
  } finally {
    // A new frame time needs no source or save checks.
    this.leave(name === "time");
  }
  return true;
};

/** Whether the page is live; sources() marks them inactive and every triggers wait while it isn't. */
Instance.prototype.setActive = function (on) {
  return this.setEnv("active", on);
};

// State, persistence

Instance.prototype.persistKey = function () {
  if (this.persisted_.length === 0) return "";
  var parts = [];
  for (var k = 0; k < this.persisted_.length; k++) {
    var w = Json.write(this.read(this.persisted_[k]));
    parts.push(w === null ? "-" : w);
  }
  return parts.join("\u0000");
};

Instance.prototype.persistedValues = function () {
  var self = this;
  return this.persisted_.map(function (i) {
    return self.read(i);
  });
};

/** The persisted values as omalauncher's file text, or null when nothing persists. */
Instance.prototype.persisted = function () {
  if (this.persisted_.length === 0) return null;
  return encodePersisted(this.c, this.persistedValues(), this.nowSeconds());
};

Instance.prototype.checkSave = function (force) {
  if (this.persisted_.length === 0 || !this.h.save) return;
  var key = this.persistKey();
  if (key === this.lastSavedKey && !force) return;
  this.lastSavedKey = key;
  try {
    this.h.save(encodePersisted(this.c, this.persistedValues(), this.nowSeconds()));
  } catch (e) {
    this.report("couldn't save persisted values: " + errorMessage(e));
  }
};

Instance.prototype.restore = function (textIn) {
  var t = textIn;
  if (t === undefined) {
    if (this.persisted_.length === 0 || !this.h.load) return;
    try {
      t = this.h.load();
    } catch (e) {
      return;
    }
  }
  if (typeof t !== "string") return;
  var self = this;
  decodePersisted(this.c, t, this.nowSeconds()).forEach(function (v, i) {
    self.write(i, v);
  });
};

/** Every state's value, as plain data. */
Instance.prototype.state = function () {
  var out = {};
  var gl = this.c.globals;
  for (var i = 0; i < gl.length; i++) if (gl[i].t === "state") setField(out, gl[i].name, this.plain(this.values[i]));
  return out;
};

/** Sets a state from outside (owl-send set): null when done, else what went wrong. */
Instance.prototype.setState = function (name, value) {
  var gl = this.c.globals;
  var i;
  var states = [];
  var at = -1;
  for (i = 0; i < gl.length; i++) {
    if (gl[i].t === "state") states.push(gl[i].name);
    if (gl[i].name === name && at < 0) at = i;
  }
  var list = states.length > 0 ? states.join(", ") : "none";
  if (at < 0) return "no state '" + name + "' (states: " + list + ")";
  if (gl[at].t !== "state") return "'" + name + "' isn't a state, so it can't be set (states: " + list + ")";
  this.enter();
  try {
    this.write(at, fromPlain(value));
    this.requestRefresh();
  } finally {
    this.leave();
  }
  return null;
};

/** Any declared name's value now (a source, state, let, history), as plain data. */
Instance.prototype.value = function (name) {
  var gl = this.c.globals;
  for (var i = gl.length - 1; i >= 0; i--) if (gl[i].name === name) return this.plain(this.read(i));
  return undefined;
};

/** An asset's base64 data, or null. */
Instance.prototype.asset = function (name) {
  var a = this.program.assets[name];
  return a ? a.base64 : null;
};

/** An asset as a data: URL, for an Image source or a font loader. */
Instance.prototype.assetUrl = function (name) {
  var a = this.program.assets[name];
  return a ? "data:" + a.mime + ";base64," + a.base64 : null;
};

/** An app's back: whether Back goes up a level inside it now. */
Instance.prototype.canGoUp = function () {
  return this.c.back ? truthy(this.evalSafe(this.c.back, this.root, "back")) : false;
};

/** Runs an app's onBack while its back holds; false when Back should leave the app instead. */
Instance.prototype.goUp = function () {
  if (!this.canGoUp()) return false;
  this.enter();
  try {
    if (this.c.onBack) this.c.onBack.run(this.root, []);
  } finally {
    this.leave();
  }
  return true;
};

/** Every source has a value or is paused: what a preview waits for. */
Instance.prototype.loaded = function () {
  var list = this.computeSources();
  for (var i = 0; i < list.length; i++) {
    if (!list[i].paused && this.values[this.sourceSlot(list[i].name)] === null) return false;
  }
  return true;
};

/**
 * Takes over the values of [old], an instance of an earlier version of the same file: sources, state and
 * histories by name and kind, and what triggers last saw, so saving the file doesn't flash "…" or run a
 * `when` again for a condition that was already true.
 */
Instance.prototype.adopt = function (old) {
  if (!old || !old.c) return;
  var gl = this.c.globals;
  var og = old.c.globals;
  for (var i = 0; i < gl.length; i++) {
    var g = gl[i];
    if (g.t !== "source" && g.t !== "state" && g.t !== "sampled") continue;
    for (var j = 0; j < og.length; j++) {
      if (og[j].name === g.name && og[j].t === g.t) {
        this.write(i, old.values[j]);
        break;
      }
    }
  }
  var ts = this.c.triggers;
  var ots = old.c.triggers;
  for (var k = 0; k < ts.length; k++) {
    if (ots[k] && ots[k].kind === ts[k].kind && old.seen[k] !== undefined) this.seen[k] = old.seen[k];
  }
  this.started = this.started || old.started;
};

// Rendering: the node tree as plain data, every property evaluated

/** A value for the renderer: colors as #rrggbb / #aarrggbb, gradients as objects, maps as objects. */
Instance.prototype.plain = function (v) {
  if (v === null || v === undefined) return null;
  if (typeof v !== "object") return v;
  if (Array.isArray(v)) {
    var out = [];
    for (var i = 0; i < v.length; i++) out.push(this.plain(v[i]));
    return out;
  }
  if (v instanceof OMap) {
    var self = this;
    var o = {};
    v.m.forEach(function (x, k) {
      setField(o, k, self.plain(x));
    });
    return o;
  }
  if (v instanceof Col) return this.colorOut(v);
  if (v instanceof Gradient) return this.gradientOut(v);
  return null;
};

Instance.prototype.colorOut = function (v) {
  var a = argbOf(v, this);
  return a === null ? null : argbString(a);
};

Instance.prototype.gradientOut = function (g) {
  var self = this;
  var c = g.coords;
  var out = { type: g.radial ? "radial" : "linear", coords: c.slice(), colors: g.colors.map(function (col) {
    var a = argbOf(col, self);
    return argbString(a === null ? 0 : a);
  }) };
  if (g.radial) {
    out.cx = c[0];
    out.cy = c[1];
    out.r = c[2];
  } else {
    out.x0 = c[0];
    out.y0 = c[1];
    out.x1 = c[2];
    out.y1 = c[3];
  }
  return out;
};

/** A background: a color, or since owl 10 a gradient (an animated background stays a color). */
Instance.prototype.paintOut = function (v, gradients) {
  if (v instanceof Gradient) return gradients ? this.gradientOut(v) : null;
  return this.colorOut(v);
};

function spanText(v) {
  return typeof v === "string" ? v : text(v);
}

function weightOut(v) {
  var n = num(v);
  return n === null || !isFinite(n) ? null : coerceIn(toInt(n), 1, 1000);
}

function sizeOut(v) {
  var n = num(v);
  return n === null || !isFinite(n) ? null : coerceIn(n, -1000, 1000);
}

Instance.prototype.spansOut = function (v) {
  var self = this;
  return iterable(v).map(function (piece) {
    if (!(piece instanceof OMap)) return { text: spanText(piece) };
    var o = { text: piece.has("text") && piece.get("text") !== null ? spanText(piece.get("text")) : piece.has("text") ? "…" : "" };
    if (piece.has("color")) o.color = self.colorOut(piece.get("color"));
    if (piece.has("font")) o.font = piece.get("font") === null ? null : toStr(piece.get("font"));
    if (piece.has("fontSize")) o.fontSize = sizeOut(piece.get("fontSize"));
    if (piece.has("fontWeight")) o.fontWeight = weightOut(piece.get("fontWeight"));
    if (piece.has("bold")) o.bold = truthy(piece.get("bold"));
    if (piece.has("italic")) o.italic = truthy(piece.get("italic"));
    if (piece.has("letterSpacing")) o.letterSpacing = sizeOut(piece.get("letterSpacing"));
    return o;
  });
};

Instance.prototype.propOut = function (kindName, name, v, el) {
  var how = PROP_OUT[name] || "plain";
  if (name === "text" && kindName === "Input") how = "strOrNull";
  if (name === "command" && kindName === "Terminal") how = "strOrNull";
  switch (how) {
    case "num":
      return numOut(v);
    case "size":
      return sizeOut(v);
    case "weight":
      return weightOut(v);
    case "lines":
      var ln = num(v);
      return ln === null || !isFinite(ln) ? null : Math.max(toInt(ln), 1);
    case "bool":
      return truthy(v);
    case "str":
      return v === null ? null : toStr(v);
    case "strOrNull":
      return v === null ? null : toStr(v);
    case "text":
      return text(v);
    case "color":
      return this.colorOut(v);
    case "paint":
      return this.paintOut(v, this.c.level >= 10 && !el.animations.has(name));
    case "fill":
      return typeof v === "string" ? v : truthy(v);
    case "padding":
      var pn = num(v);
      if (pn !== null) return Math.max(isFinite(pn) ? pn : 0, 0);
      if (Array.isArray(v) && (v.length === 2 || v.length === 4)) {
        return v.map(function (x) {
          var n = num(x);
          return n === null || !isFinite(n) || n < 0 ? 0 : n;
        });
      }
      return null;
    case "pair":
      if (!Array.isArray(v)) return null;
      var a = v.length > 0 ? num(v[0]) : null;
      var b = v.length > 1 ? num(v[1]) : null;
      return [a === null ? 0 : a, b === null ? 0 : b];
    case "nums":
      var out = [];
      iterable(v).forEach(function (x) {
        var n = num(x);
        if (n !== null) out.push(n);
      });
      return out;
    case "area":
      if (!truthy(v)) return false;
      var col = typeof v === "boolean" ? null : this.colorOut(v);
      return col === null ? true : col;
    case "spans":
      return this.spansOut(v);
    case "uniforms":
      if (!(v instanceof OMap)) return null;
      var self = this;
      var u = {};
      v.m.forEach(function (x, k) {
        if (Array.isArray(x)) {
          setField(u, k, x.map(function (f) {
            var n = num(f);
            return n === null ? 0 : n;
          }));
        } else if (num(x) !== null) {
          setField(u, k, num(x));
        } else {
          var c = self.colorOut(x);
          if (c !== null) setField(u, k, c);
        }
      });
      return u;
  }
  return this.plain(v);
};

function keyText(k) {
  if (typeof k === "string") return k;
  return toStr(k);
}

Instance.prototype.renderNodes = function (nodes, env, key, ctx) {
  var out = [];
  for (var i = 0; i < nodes.length; i++) {
    var node = nodes[i];
    var k = key + "/" + i;
    var j;
    if (node.t === "el") {
      var el = this.renderElement(node, env, k, ctx);
      if (el) out.push(el);
    } else if (node.t === "if") {
      var cond = truthy(this.evalSafe(node.cond, env, "if"));
      var sub = this.renderNodes(cond ? node.then : node.orElse, env, k + (cond ? "t" : "e"), ctx);
      for (j = 0; j < sub.length; j++) out.push(sub[j]);
    } else if (node.t === "for") {
      var list = iterable(this.evalSafe(node.list, env, "for"));
      var used = new Map();
      for (var n = 0; n < list.length; n++) {
        var childEnv = env.child([list[n], n]);
        var kv = node.key ? this.evalSafe(node.key, childEnv, "for key") : n;
        var ks = keyText(kv);
        var dup = used.get(ks) || 0;
        used.set(ks, dup + 1);
        if (dup > 0) ks += "~" + dup;
        var items = this.renderNodes(node.body, childEnv, k + "[" + ks + "]", ctx);
        for (j = 0; j < items.length; j++) out.push(items[j]);
      }
    } else if (node.t === "lets") {
      var frame = env.lets(node.values, true, "let");
      var inner = this.renderNodes(node.children, frame, k, ctx);
      for (j = 0; j < inner.length; j++) out.push(inner[j]);
    } else if (node.t === "use") {
      // Parameters are evaluated in the caller, lazily, so they stay live.
      var cells = [];
      for (j = 0; j < node.args.length; j++) {
        var cell = new Cell(node.args[j], true, node.component + " parameter");
        cell.env = env;
        cells.push(cell);
      }
      var params = new Env(this, this.root, cells);
      if (node.wrapper.size === 0) {
        var body = this.renderNodes(node.body, params, k, ctx);
        for (j = 0; j < body.length; j++) out.push(body[j]);
      } else {
        var box = this.renderElement({ t: "el", kind: "Box", props: node.wrapper, handlers: new Map(), animations: new Map(), children: [], pos: node.pos }, env, k, ctx);
        if (box) {
          box.component = node.component;
          box.children = this.renderNodes(node.body, params, k + "/c", ctx);
          out.push(box);
        }
      }
    }
  }
  return out;
};

Instance.prototype.renderElement = function (node, env, key, ctx) {
  var self = this;
  var kindName = node.kind;
  if (node.props.has("visible") && !truthy(this.evalSafe(node.props.get("visible"), env, kindName + ".visible"))) return null;
  var props = {};
  node.props.forEach(function (ev, name) {
    if (name === "visible") return;
    setField(props, name, self.propOut(kindName, name, self.evalSafe(ev, env, kindName + "." + name), node));
  });
  var hs = {};
  node.handlers.forEach(function (action, name) {
    var id = key + "#" + name;
    ctx.handlers.set(id, { action: action, env: env });
    hs[name] = id;
  });
  var out = { type: kindName, key: key, props: props, handlers: hs, children: [] };
  if (node.animations.size > 0) {
    var anims = {};
    node.animations.forEach(function (ev, name) {
      setField(anims, name, self.plain(self.evalSafe(ev, env, "animate " + name)));
    });
    out.animations = anims;
  }
  if (kindName === "Canvas") {
    ctx.canvases.set(key, { node: node, env: env });
    out.canvas = key;
    var size = this.canvasSizes.get(key);
    if (!size && ctx.opts && typeof ctx.opts.canvasSize === "function") size = ctx.opts.canvasSize(key);
    if (!size) size = [typeof props.width === "number" ? props.width : typeof props.size === "number" ? props.size : 0, typeof props.height === "number" ? props.height : typeof props.size === "number" ? props.size : 0];
    out.drawSize = [size[0], size[1]];
    out.draw = this.paintCanvas(node, env, size[0], size[1]);
  } else {
    var kind = KINDS.get(kindName);
    if (kind && kind.children === "UI") out.children = this.renderNodes(node.children, env, key, ctx);
  }
  return out;
};

/**
 * The tree for "main" (the tile, the face, or the app's view) or "screen" (a widget's screen { }):
 * {type, key, props, handlers, children, ...}, every property evaluated. Handlers are ids for dispatch().
 */
Instance.prototype.render = function (which, opts) {
  var c = this.c;
  // An app and a panel are views of their own: no tile, no screen { }.
  var isApp = c.kind === "app" || c.kind === "panel";
  var rootKey = which === "screen" && !isApp ? "screen" : "main";
  var nodes = rootKey === "main" ? (isApp ? c.screen : c.root) : c.screen;
  if (!nodes) return null;
  var ctx = { handlers: new Map(), canvases: new Map(), opts: opts || {} };
  // Theme colors are asked for again each pass: the theme may have changed since the last.
  this.colorCache = new Map();
  var children = this.renderNodes(nodes, this.root, rootKey, ctx);
  var props = {};
  var hs = {};
  var id;
  if (rootKey === "main" && c.kind === "panel") {
    // What the prompt bar says Enter does: null without enter, "" for nothing to say.
    props.enter = c.enter ? text(this.evalSafe(c.enter, this.root, "enter")) : null;
    if (c.onSubmit) {
      id = "main#onSubmit";
      ctx.handlers.set(id, { action: c.onSubmit, env: this.root });
      hs.onSubmit = id;
    }
    if (c.onKey) {
      id = "main#onKey";
      ctx.handlers.set(id, { action: c.onKey, env: this.root });
      hs.onKey = id;
    }
  } else if (rootKey === "main" && isApp) {
    props.title = c.screenTitle ? text(this.evalSafe(c.screenTitle, this.root, "title")) : c.name;
    props.back = this.canGoUp();
    props.edge = !!c.edge;
    // Whether the status bar stays over the app now (owl 11): true unless it says otherwise.
    props.statusBar = c.statusBar ? truthy(this.evalSafe(c.statusBar, this.root, "statusBar")) : true;
    if (c.onBack) {
      id = "main#onBack";
      ctx.handlers.set(id, { action: c.onBack, env: this.root });
      hs.onBack = id;
    }
  } else if (rootKey === "main") {
    props.padding = c.padding;
    props.background = c.background ? this.paintOut(this.evalSafe(c.background, this.root, "background"), c.level >= 10) : null;
    if (c.isFace) props.statusBar = c.statusBar ? truthy(this.evalSafe(c.statusBar, this.root, "statusBar")) : true;
    if (c.onTap) {
      id = "main#onTap";
      ctx.handlers.set(id, { action: c.onTap, env: this.root });
      hs.onTap = id;
    }
  } else {
    props.title = c.screenTitle ? text(this.evalSafe(c.screenTitle, this.root, "title")) : c.name;
  }
  this.handlerTables[rootKey] = ctx.handlers;
  this.canvasTables[rootKey] = ctx.canvases;
  return {
    type: isApp ? c.kind : rootKey === "screen" ? "screen" : c.kind,
    key: rootKey,
    props: props,
    handlers: hs,
    children: children,
    level: c.level,
    animated: c.animated,
    longPress: rootKey === "screen" || c.kind !== "widget",
  };
};

/** Runs a handler by its id from render(), with its values ([x, y], [dx, dy, x, y], [value], or {x, y, ...}). */
Instance.prototype.dispatch = function (handlerId, args) {
  if (this.stopped) return false;
  var h = this.handlerTables.main.get(handlerId) || this.handlerTables.screen.get(handlerId);
  if (!h) {
    if (handlerId === "main#onTap" && this.c.onTap) h = { action: this.c.onTap, env: this.root };
    else if (handlerId === "main#onBack" && this.c.onBack) h = { action: this.c.onBack, env: this.root };
    else if (handlerId === "main#onSubmit" && this.c.onSubmit) h = { action: this.c.onSubmit, env: this.root };
    else if (handlerId === "main#onKey" && this.c.onKey) h = { action: this.c.onKey, env: this.root };
    else return false;
  }
  var params = h.action.params;
  var values = [];
  for (var i = 0; i < params.length; i++) {
    var raw;
    if (Array.isArray(args)) raw = args[i];
    else if (args && typeof args === "object") raw = args[params[i]];
    else if (i === 0) raw = args;
    values.push(fromPlain(raw === undefined ? null : raw));
  }
  this.enter();
  try {
    h.action.run(h.env, values);
  } finally {
    this.leave();
  }
  return true;
};

// Canvas: drawing calls as plain objects, in dp, at a size the renderer gives

/** A Canvas's drawing calls at [width] x [height] dp; canvasId is its node's key (render() gives it as `canvas`). */
Instance.prototype.draw = function (canvasId, width, height) {
  var c = this.canvasTables.main.get(canvasId) || this.canvasTables.screen.get(canvasId);
  if (!c) return [];
  var w = Number(width) || 0;
  var h = Number(height) || 0;
  this.canvasSizes.set(canvasId, [w, h]);
  this.colorCache = new Map();
  return this.paintCanvas(c.node, c.env, w, h);
};

Instance.prototype.paintCanvas = function (node, env, w, h) {
  var ops = [];
  var count = { n: 0 };
  var frame = env.child([w, h]);
  var b = this.budget;
  if (b.depth++ === 0) b.steps = 0;
  try {
    this.paint(node.children, frame, ops, count);
  } catch (e) {
    this.report("Canvas: " + (e instanceof RangeError ? "too deeply nested" : errorMessage(e)));
  } finally {
    b.depth--;
  }
  return ops;
};

Instance.prototype.paint = function (nodes, env, out, count) {
  for (var j = 0; j < nodes.length; j++) {
    var n = nodes[j];
    if (n.t === "draw") this.drawOp(n, env, out, count);
    else if (n.t === "if") this.paint(truthy(n.cond.run(env)) ? n.then : n.orElse, env, out, count);
    else if (n.t === "for") {
      var list = iterable(n.list.run(env));
      for (var i = 0; i < list.length; i++) this.paint(n.body, env.child([list[i], i]), out, count);
    } else if (n.t === "lets") {
      // Each let is worked out once per draw, on first use.
      this.paint(n.children, env.lets(n.values, false), out, count);
    }
  }
};

Instance.prototype.brush = function (v) {
  if (v === undefined || v === null) return v === null ? null : undefined;
  if (v instanceof Gradient) return this.gradientOut(v);
  return this.colorOut(v);
};

Instance.prototype.sprite = function (rows) {
  var s = this.sprites.get(rows);
  if (s) return s;
  if (this.sprites.size >= MAX_SPRITES) this.sprites.clear();
  s = parseSprite(rows);
  this.sprites.set(rows, s);
  return s;
};

function pointOf(v) {
  if (Array.isArray(v)) {
    if (v.length < 2) return null;
    var a = num(v[0]);
    var b = num(v[1]);
    return [a === null ? 0 : a, b === null ? 0 : b];
  }
  if (v instanceof OMap) {
    if (!v.has("x") || !v.has("y")) return null;
    var x = num(v.get("x"));
    var y = num(v.get("y"));
    return [x === null ? 0 : x, y === null ? 0 : y];
  }
  return null;
}

Instance.prototype.drawOp = function (n, env, out, count) {
  if (++count.n > MAX_OPS) throw new WidgetError("more than " + MAX_OPS + " drawing calls in one frame");
  var op = n.op;
  var values = op === "path" || op === "text" || op === "image" || op === "sprite" ? 1 : 0;
  var first = values > 0 ? n.args[0].run(env) : null;
  var v = [];
  for (var i = values; i < n.args.length; i++) {
    var x = num(n.args[i].run(env));
    v[i] = x === null ? 0 : x;
  }
  function opt(k) {
    return n.args.length > k ? v[k] : 0;
  }
  var children;
  if (op === "translate" || op === "rotate" || op === "scale") {
    children = [];
    var g;
    if (op === "translate") g = { op: op, x: v[0], y: v[1] };
    else if (op === "rotate") g = { op: op, deg: v[0], cx: opt(1), cy: opt(2) };
    else g = { op: op, sx: v[0], sy: n.args.length > 1 ? v[1] : v[0], cx: opt(2), cy: opt(3) };
    this.paint(n.children, env, children, count);
    g.children = children;
    out.push(g);
    return;
  }
  var named = n.named;
  function get(k) {
    var e = named.get(k);
    return e === undefined ? undefined : e.run(env);
  }
  var wv = get("width");
  var wn = wv === undefined ? null : num(wv);
  var width = wn === null ? 1 : wn;
  var capv = get("cap");
  var capText = capv === undefined || capv === null ? "" : toStr(capv);
  var cap = capText === "round" || capText === "square" ? capText : "butt";
  var strokeV = get("stroke");
  var stroke = strokeV === undefined ? null : this.brush(strokeV);
  var fillV = get("fill");
  var fill = fillV === undefined ? null : this.brush(fillV);
  if (fill === null || fill === undefined) {
    if (stroke === null || stroke === undefined) {
      var colorV = get("color");
      fill = colorV === undefined ? null : this.brush(colorV);
      if (fill === null || fill === undefined) fill = this.colorOut(new Col("foreground", GRAY));
    } else {
      fill = null;
    }
  }
  if (stroke === undefined) stroke = null;
  var o;
  switch (op) {
    case "rect":
      var rv = get("radius");
      var rn = rv === undefined ? null : num(rv);
      o = { op: op, x: v[0], y: v[1], w: v[2], h: v[3], radius: rn === null ? 0 : rn, fill: fill, stroke: stroke, strokeWidth: width, cap: cap };
      break;
    case "circle":
      o = { op: op, cx: v[0], cy: v[1], r: v[2], fill: fill, stroke: stroke, strokeWidth: width };
      break;
    case "arc":
      // 0 degrees is 12 o'clock, clockwise, like a clock or a gauge.
      o = { op: op, cx: v[0], cy: v[1], r: v[2], start: v[3], sweep: v[4], fill: fill, stroke: stroke, strokeWidth: width, cap: cap };
      break;
    case "line":
      o = { op: op, x1: v[0], y1: v[1], x2: v[2], y2: v[3], color: stroke !== null ? stroke : fill, strokeWidth: width, cap: cap };
      break;
    case "path":
      var points = [];
      iterable(first).forEach(function (p) {
        var pt = pointOf(p);
        if (pt) points.push(pt);
      });
      if (points.length < 2) return;
      // An unclosed path is a line: only filled when asked to.
      o = { op: op, points: points, closed: truthy(get("closed")), fill: named.has("fill") ? fill : null, stroke: stroke, strokeWidth: width, cap: cap };
      break;
    case "text":
      var styled = this.c.level >= 10;
      var cv = named.has("color") ? get("color") : named.has("fill") ? get("fill") : 0;
      var color = this.colorOut(cv);
      if (color === null) color = this.colorOut(new Col("foreground", GRAY));
      var sizeV = get("size");
      var sn = sizeV === undefined ? null : num(sizeV);
      var alignV = get("align");
      o = { op: op, x: v[1], y: v[2], size: sn === null ? 13 : sn, color: color, align: alignV === undefined || alignV === null ? "start" : toStr(alignV), bold: truthy(get("bold")) };
      if (styled && Array.isArray(first)) o.spans = this.spansOut(first);
      else o.text = text(first);
      if (styled) {
        var fv = get("font");
        o.font = fv === undefined || fv === null ? null : toStr(fv);
        o.fontWeight = named.has("fontWeight") ? weightOut(get("fontWeight")) : null;
        o.italic = truthy(get("italic"));
        o.letterSpacing = named.has("letterSpacing") ? sizeOut(get("letterSpacing")) : null;
      }
      break;
    case "image":
      var ic = get("color");
      o = { op: op, src: first === null ? null : toStr(first), x: v[1], y: v[2], w: v[3], h: v[4], color: ic === undefined ? null : this.colorOut(ic) };
      break;
    case "sprite":
      var sp = this.sprite(first);
      count.n += sp.size - 1;
      if (count.n > MAX_OPS) throw new WidgetError("more than " + MAX_OPS + " drawing calls in one frame (a sprite run counts as one)");
      var px = v[3];
      var palette = get("palette");
      var pal = palette instanceof OMap ? palette : null;
      var brushes = new Map();
      var rects = [];
      for (var r = 0; r < sp.size; r++) {
        var letter = sp.letters.charAt(r);
        var b;
        if (pal === null) b = fill;
        else {
          if (!brushes.has(letter)) brushes.set(letter, pal.has(letter) ? this.brush(pal.get(letter)) : null);
          b = brushes.get(letter);
        }
        if (b === null || b === undefined) continue;
        var col = sp.runs[3 * r];
        var row = sp.runs[3 * r + 1];
        var len = sp.runs[3 * r + 2];
        rects.push([v[1] + col * px, v[2] + row * px, len * px, px, b]);
      }
      o = { op: op, x: v[1], y: v[2], pixel: px, rects: rects };
      break;
    case "clip":
      children = [];
      this.paint(n.children, env, children, count);
      o = { op: op, x: v[0], y: v[1], w: v[2], h: v[3], children: children };
      break;
    case "layer":
      children = [];
      this.paint(n.children, env, children, count);
      o = { op: op, alpha: coerceIn(v[0], 0, 1), children: children };
      break;
  }
  if (o) out.push(o);
};

/** Public methods never throw into the host: an engine bug is reported as "internal error: ..." instead. */
function guard(name, fallback) {
  var f = Instance.prototype[name];
  Instance.prototype[name] = function () {
    try {
      return f.apply(this, arguments);
    } catch (e) {
      this.depth = 0;
      this.settling = false;
      this.report("internal error in " + name + ": " + errorMessage(e));
      return typeof fallback === "function" ? fallback() : fallback;
    }
  };
}

guard("render", null);
guard("draw", function () {
  return [];
});
guard("dispatch", false);
guard("tick", undefined);
guard("nextDue", null);
guard("sources", function () {
  return [];
});
guard("setSource", false);
guard("setSourceResult", false);
guard("setEnv", false);
guard("start", undefined);
guard("goUp", false);
guard("setState", "internal error");
guard("adopt", undefined);

/** A running widget, face or app for [program] (compile(...).program), driven by [host]. */
function createInstance(program, host) {
  return new Instance(program, host);
}

/** Display text for a value: null as "…", command output trimmed. */
function toText(v) {
  return text(fromPlain(v));
}

/** Internals for tests and tools; not part of the contract. */
/**
 * A file without its comments, for an agent reviewing a shared widget: comments are where a sender would speak to
 * the reviewer (omalauncher's review copy drops them too). Every token stays exactly as written, so nothing a widget
 * runs can be hidden by the stripping; between tokens there is only space and comments, so only those go, the
 * line breaks kept. A file that doesn't lex goes as it is.
 */
function withoutComments(src) {
  var tokens;
  try {
    tokens = new Lexer(src).run();
  } catch (e) {
    return src;
  }
  function gap(text) {
    return text.replace(/\/\*[\s\S]*?\*\//g, function (c) {
      return c.replace(/[^\n]/g, "");
    }).replace(/\/\/[^\n]*/g, "");
  }
  var out = "";
  var at = 0;
  for (var i = 0; i < tokens.length; i++) {
    var t = tokens[i];
    if (t.type === "Eof") break;
    out += gap(src.substring(at, t.pos)) + t.text;
    at = t.pos + t.text.length;
  }
  out += gap(src.substring(at));
  return out.replace(/[ \t]+$/gm, "").replace(/\n{3,}/g, "\n\n").replace(/^\n+/, "");
}

var internals = {
  withoutComments: withoutComments,
  Json: Json,
  ShellWords: ShellWords,
  parseSprite: parseSprite,
  encodePersisted: encodePersisted,
  decodePersisted: decodePersisted,
  persistedSlots: persistedSlots,
  iterable: iterable,
  builtins: BUILTINS,
  fmtTime: fmtTime,
  parseTime: parseTime,
  fmtNum: fmtNum,
  javaFixed: javaFixed,
  toStr: toStr,
  text: text,
  fromPlain: fromPlain,
  OMap: OMap,
  Col: Col,
  Args: Args,
  MAX_LIST: MAX_LIST,
  VALUE: VALUE,
  NUMBER: NUMBER,
  IF_LINUX: IF_LINUX,
  zoneArg: zoneArg,
};

export { compile, createInstance, configure, kindOf, toText, LEVEL, internals };
