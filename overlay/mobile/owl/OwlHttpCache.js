.pragma library
// The answers of OWL widgets' http sources, by URL and headers, shared by
// every running widget: a widget built again or shown again (home hidden
// behind the drawer, a page away, a tile rebuilt) shows its last answer at
// once and asks the network only when its `every` is up. October 20: the
// weather widget fetched wttr.in again each time home came back.
var answers = {};

function key(url, headers) {
    return url + "\n" + JSON.stringify(headers || {});
}

// A successful answer younger than maxAgeMs: {at, result}, or null.
function get(url, headers, maxAgeMs) {
    const a = answers[key(url, headers)];
    return a && Date.now() - a.at < maxAgeMs ? a : null;
}

function put(url, headers, result) {
    answers[key(url, headers)] = { at: Date.now(), result: result };
}
