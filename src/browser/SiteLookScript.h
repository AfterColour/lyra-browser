// Lyra — свой вид сайта: сценарий, который меняет цвета, шрифт и правила CSS открытой страницы.
#pragma once

// Every page, main frame, document start. Does nothing on a site without a look of its own; then
// window.__lyraLook(look) (the panel) turns it on, changes it or, with null, turns it off.
//
// Colours are measured once per element and kept as attributes that name the ORIGINAL colour
// (data-lyra-b="12"); one constructed style sheet says what each of them looks like now. Changing
// the palette rewrites the sheet only, and taking the sheet away brings the page back as it was.
const char kLookScript1[] = R"JS((function (R) {
  if (window.__lyraLook || (location.protocol !== 'http:' && location.protocol !== 'https:')) return;
  var h = location.host.toLowerCase();
  if (h.indexOf('www.') === 0) h = h.slice(4);
  // b background, c text, e borders, g gradient, s fill, t stroke, d a form control, f font (m: no transitions now)
  var A = 'data-lyra-', KINDS = ['b', 'c', 'e', 'g', 's', 't', 'd', 'f'];
  var SKIP = /^(HEAD|SCRIPT|STYLE|LINK|META|TITLE|BASE|NOSCRIPT|TEMPLATE|IMG|PICTURE|SOURCE|VIDEO|AUDIO|CANVAS|IFRAME|EMBED|OBJECT|BR|WBR|defs|symbol|clipPath|mask|filter|linearGradient|radialGradient|pattern|image)$/;
  var C = null, F = '', on = false, sheet = null, own = null, ownText = '', roots = [], watchers = [];
  var ids = {}, rec = new WeakMap(), trans = new WeakSet(), given = new Set(), parsed = new Map();
  var base = 1, baseText = 'rgb(255, 255, 255)', queue = [], at = 0, frame = 0, held = false;
  KINDS.forEach(function (k) { ids[k] = new Map(); });

  // ---- colours
  var probe = null;
  function parse(s) {
    var v = parsed.get(s);
    if (v) return v;
    if (s.indexOf('rgb') === 0) v = (s.match(/[\d.]+/g) || []).map(Number);
    else {                                   // oklch(), color(): a canvas turns them into rgb
      try {
        probe = probe || document.createElement('canvas').getContext('2d', { willReadFrequently: true });
        probe.clearRect(0, 0, 1, 1); probe.fillStyle = '#0000'; probe.fillStyle = s; probe.fillRect(0, 0, 1, 1);
        var d = probe.getImageData(0, 0, 1, 1).data;
        v = [d[0], d[1], d[2], Math.round(d[3] / 2.55) / 100];
      } catch (e) { v = []; }
    }
    if (v.length < 3) v = [0, 0, 0, 0];
    if (v.length < 4) v.push(1);
    if (parsed.size > 4000) parsed.clear();
    parsed.set(s, v);
    return v;
  }
  function luma(v) { return (0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]) / 255; }
  function chroma(v) { return (Math.max(v[0], v[1], v[2]) - Math.min(v[0], v[1], v[2])) / 255; }
  // How far the colour is from the page's background towards the other end: 0 becomes the chosen
  // background, 1 the chosen text colour. The hue is laid over that.
  function shift(s, text) {
    var v = parse(s);
    if (!v[3]) return s;
    var l = luma(v), p = base > 0.5 ? (base - l) / base : (l - base) / (1 - base), out = [];
    if (text) p *= 1.12;
    p = Math.max(-0.2, Math.min(1, p));
    for (var i = 0; i < 3; i++)
      out[i] = Math.max(0, Math.min(255, Math.round(C[0][i] + (C[1][i] - C[0][i]) * p + (v[i] - l * 255) * 0.9)));
    s = v[3] < 1 ? 'rgba(' + out.join(', ') + ', ' + v[3] + ')' : 'rgb(' + out.join(', ') + ')';
    given.add(s);
    return s;
  }
  function value(key, text) {
    if (key[0] === 'K') return key.slice(1);                       // stays as the page has it
    if (key[0] === 'L') { var s = 'rgb(' + C[2].slice(0, 3).join(', ') + ')'; given.add(s); return s; }
    return shift(key, text);
  }
  function rule(k, key, id) {
    var sel = '[' + A + k + '="' + id + '"]:not(#_):not(#_)', d;   // (stronger than the page's own !important)
    if (k === 'f') return F ? sel + '{font-family:' + F + '!important}' : sel + '{}';
    if (!C) return sel + '{}';
    if (k === 'b') d = 'background-color:' + value(key);
    else if (k === 'c') d = 'color:' + value(key, true);
    else if (k === 'd') d = 'color-scheme:' + (luma(C[0]) < 0.5 ? 'dark' : 'light');
    else if (k === 'e' && key === 'I') d = 'border-style:solid!important;border-color:' + shift('rgb(170, 170, 170)');
    else if (k === 'e') d = 'border-color:' + key.split('|').map(function (x) { return value(x); }).join(' ');
    else if (k === 'g') d = 'background-image:' + key.replace(/(rgba?|color|oklch|oklab|lab|lch)\([^)]*\)/g, function (x) { return shift(x); });
    else if (k === 's') d = 'fill:' + value(key, true);
    else d = 'stroke:' + value(key, true);
    return sel + '{' + d + '!important}';
  }
  function idOf(k, key) {
    var id = ids[k].get(key);
    if (id === undefined) {
      if (ids[k].size > 1500) return -1;
      id = ids[k].size;
      ids[k].set(key, id);
      try { sheet.insertRule(rule(k, key, id), sheet.cssRules.length); } catch (e) {}
    }
    return id;
  }
  function write() {
    given.clear();
    var css = '';
    if (C) css += 'html:not(#_):not(#_){background-color:' + shift(baseText) + '!important}' +
                  'html,body{background-image:none!important}' +
                  '[' + A + 'm],[' + A + 'm]::before,[' + A + 'm]::after{transition:none!important}';
    KINDS.forEach(function (k) {
      if (k === 'f' ? F : C) ids[k].forEach(function (id, key) { css += rule(k, key, id); });
    });
    sheet.replaceSync(css);
  }
)JS";

const char kLookScript2[] = R"JS(
  // ---- elements
  function parentOf(el) { return el.assignedSlot || el.parentElement || (el.getRootNode() || {}).host || null; }
  function originalColor(el) {
    for (; el; el = parentOf(el)) { var r = rec.get(el); if (r && r.c) return r.c; }
    return 'rgb(0, 0, 0)';
  }
  function photo(cs, el) {                   // a picture behind text, which then keeps its colours
    if (cs.backgroundImage.indexOf('url(') < 0 || el === document.body || el === document.documentElement) return false;
    if (/cover|100%/.test(cs.backgroundSize)) return el.offsetWidth > 60 && el.offsetHeight > 40;
    return el.offsetWidth > 300 && el.offsetHeight > 150;
  }
  // A large dark part of a light page (a header, a footer) stays as it is under a dark look.
  function island(v, el) {
    return base > 0.5 && luma(C[0]) < 0.4 && v[3] > 0.9 && luma(v) < 0.25 && el !== document.body && el !== document.documentElement &&
      (el.offsetWidth > innerWidth * 0.5 || el.offsetHeight > innerHeight * 0.5);
  }
  var FORM = /^(INPUT|SELECT|TEXTAREA|PROGRESS|METER)$/, ICONS = /icon|awesome|symbol|glyph|material|emoji|icomoon|fontello|(^|["' ])fa[ -]/i, MONO = /mono|consol|courier|menlo/i;
  function iconText(el) {
    var n = el.firstChild;
    return !!n && n.nodeType === 3 && /[\uE000-\uF8FF]/.test(n.data.slice(0, 4));
  }
  var SIDES = ['Top', 'Right', 'Bottom', 'Left'];
  function read(el, plan) {
    var cs = getComputedStyle(el), up = parentOf(el), pcs = up ? getComputedStyle(up) : null;
    var r = { b: '', c: '', photo: false }, svg = el instanceof SVGElement;
    if (/[1-9]/.test(cs.transitionDuration)) trans.add(el);
    if (F && !svg) wantsFont(el, cs.fontFamily, pcs && pcs.fontFamily, plan);
    if (C) {
      var inPhoto = !!(up && (rec.get(up) || {}).photo), bg = cs.backgroundColor, v = parse(bg);
      if (!svg) {
        r.photo = photo(cs, el) || (inPhoto && (v[3] < 0.5 || luma(v) < 0.4)) || island(v, el);
        if (v[3] > 0 && !given.has(bg)) {
          // (the dimming behind a dialog stays dark)
          var dim = v[3] > 0.2 && v[3] < 0.95 && luma(v) < 0.3 && el.offsetWidth > innerWidth * 0.7 && el.offsetHeight > innerHeight * 0.7;
          r.b = bg;
          if (!r.photo && !dim) plan.push(el, 'b', bg);
        }
        var img = cs.backgroundImage;
        if (img !== 'none' && img.indexOf('gradient(') >= 0 && img.indexOf('url(') < 0 && img.length < 1500 && !inPhoto) plan.push(el, 'g', img);
        if (FORM.test(el.tagName)) plan.push(el, 'd', 'd');
        var e = [], same = true, inset = /inset|outset/.test(cs.borderTopStyle);
        for (var i = 0; i < 4; i++) {
          var c = cs['border' + SIDES[i] + 'Color'];
          var stays = c === cs.color || given.has(c) || !(parseFloat(cs['border' + SIDES[i] + 'Width']) > 0);
          if (!stays) same = false;
          e.push(stays ? 'K' + (c === cs.color ? 'currentcolor' : c) : c);
        }
        if (!r.photo && (inset || !same)) plan.push(el, 'e', inset ? 'I' : e.join('|'));
      } else r.photo = inPhoto;
      var mine = cs.color, inherits = pcs ? mine === pcs.color || given.has(mine) : false;
      if (!inherits) r.c = mine;
      if (!inherits || r.photo !== inPhoto) {
        var orig = r.c = inherits ? originalColor(up) : mine;
        var link = !r.photo && isLink(el, orig, v);
        plan.push(el, 'c', link ? 'L' : (r.photo ? 'K' : '') + orig);
      }
      if (svg && !r.photo) {
        var root = el.localName === 'svg';
        ['fill', 'stroke'].forEach(function (n) {
          var x = cs[n];
          if (paints(x) && x !== cs.color && (root || !pcs || x !== pcs[n])) plan.push(el, n === 'fill' ? 's' : 't', x);
        });
      }
    }
    rec.set(el, r);
  }
  // A colour equal to the parent's may be inherited or the element's own: now that the parent's has
  // changed, its own ones still show the page's colours.
  function recheck(el, plan) {
    var r = rec.get(el), cs = getComputedStyle(el), svg = el instanceof SVGElement;
    if (F && !svg && !el.hasAttribute(A + 'f')) wantsFont(el, cs.fontFamily, '', plan);
    if (!C || r.photo) return;
    if (!el.hasAttribute(A + 'c') && !given.has(cs.color)) {
      r.c = cs.color;
      plan.push(el, 'c', (isLink(el, cs.color, parse(cs.backgroundColor)) ? 'L' : cs.color));
    }
    if (svg) {
      if (!el.hasAttribute(A + 's') && paints(cs.fill)) plan.push(el, 's', cs.fill);
      if (!el.hasAttribute(A + 't') && paints(cs.stroke)) plan.push(el, 't', cs.stroke);
    } else if (!el.hasAttribute(A + 'e')) {
      var e = [], any = false;
      for (var i = 0; i < 4; i++) {
        var c = cs['border' + SIDES[i] + 'Color'], own = parseFloat(cs['border' + SIDES[i] + 'Width']) > 0 && !given.has(c) && parse(c)[3] > 0;
        any = any || own;
        e.push(own ? c : 'Kcurrentcolor');
      }
      if (any) plan.push(el, 'e', e.join('|'));
    }
  }
  function paints(x) { return !!x && x !== 'none' && x.indexOf('url') < 0 && !given.has(x); }
  function isLink(el, color, back) { return el.localName === 'a' && el.hasAttribute('href') && chroma(parse(color)) > 0.12 && back[3] < 0.5; }
  function wantsFont(el, ff, up, plan) {
    if (ff !== up && ff.replace(/"/g, '') !== given.font && !ICONS.test(ff.split(',')[0]) && !MONO.test(ff) && !iconText(el)) plan.push(el, 'f', 'f');
  }
  function put(plan) {
    for (var i = 0; i < plan.length; i += 3) {
      var id = idOf(plan[i + 1], plan[i + 2]);
      if (id >= 0) plan[i].setAttribute(A + plan[i + 1], id);
    }
  }
  function measure(list) {
    var still = [], plan = [], todo = [], i, k;
    for (i = 0; i < list.length; i++) {
      var el = list[i];
      if (!el.isConnected || SKIP.test(el.tagName)) continue;
      todo.push(el);
      if (!rec.has(el)) continue;
      if (trans.has(el)) { el.setAttribute(A + 'm', ''); still.push(el); }
      for (k = 0; k < KINDS.length; k++) if (el.hasAttribute(A + KINDS[k])) el.removeAttribute(A + KINDS[k]);
    }
    for (i = 0; i < todo.length; i++) read(todo[i], plan);
    for (i = 0; i < todo.length; i++)
      if (trans.has(todo[i]) && !todo[i].hasAttribute(A + 'm')) { todo[i].setAttribute(A + 'm', ''); still.push(todo[i]); }
    put(plan);
    plan = [];
    for (i = 0; i < todo.length; i++) recheck(todo[i], plan);
    put(plan);
    if (still.length) {                      // the new colours are there before transitions come back
      void getComputedStyle(still[0]).color;
      still.forEach(function (x) { x.removeAttribute(A + 'm'); });
    }
    for (i = 0; i < todo.length; i++) if (todo[i].shadowRoot) adopt(todo[i].shadowRoot);
  }
  function under(root, limit, out) {
    out = out || [];
    if (root.nodeType === 1) out.push(root);
    var all = root.querySelectorAll('*');
    for (var i = 0, n = 0; i < all.length && n < limit; i++) {
      var el = all[i];
      if (el.ownerSVGElement && el.parentNode.childElementCount > 300) continue;       // (a map, a chart)
      out.push(el);
      n++;
    }
    return out;
  }
  function add(list) {
    for (var i = 0; i < list.length; i++) queue.push(list[i]);
    if (queue.length > at && !frame) frame = requestAnimationFrame(step);
  }
  function step() {
    frame = 0;
    if (!on) { queue = []; at = 0; return; }
    attach(document);
    if (!held) {
      var end = performance.now() + (document.readyState === 'complete' ? 7 : 16);
      while (at < queue.length && performance.now() < end) {
        var part = queue.slice(at, at + 120);
        at += part.length;               // (measuring may add a component's contents to the queue)
        measure(part);
      }
    }
    if (at < queue.length) frame = requestAnimationFrame(step);
    else { queue = []; at = 0; rebase(); }
  }
  // The page's own background: what most of the window shows, else html's or body's.
  function backOf(el) {
    for (; el; el = parentOf(el)) {
      var c = (rec.get(el) || {}).b;
      if (c && parse(c)[3] >= 0.5) return c;
    }
    return '';
  }
  function canvas() {
    return backOf(document.body) || (/dark/.test(getComputedStyle(document.documentElement).colorScheme) &&
      matchMedia('(prefers-color-scheme: dark)').matches ? 'rgb(18, 18, 18)' : 'rgb(255, 255, 255)');
  }
  function rebase() {
    if (!C || !document.body) return;
    var root = canvas(), own = luma(parse(root)), same = 0, seen = [];
    [[.5, .5], [.45, .2], [.55, .8], [.25, .4], [.75, .6], [.3, .7], [.7, .3], [.2, .9], [.8, .1]].forEach(function (p) {
      var e = document.elementFromPoint(innerWidth * p[0], innerHeight * p[1]);
      var l = luma(parse(e && backOf(e) || root));
      if (Math.abs(l - own) < 0.005) same++;
      seen.push(l);
    });
    seen.sort(function (x, y) { return x - y; });
    var b = same >= 3 ? own : seen[4];
    if (b > 0.35 && b < 0.65) b = own;               // (a middle tone says nothing)
    b = b > 0.5 ? Math.max(0.75, b) : Math.min(0.25, b);
    if (Math.abs(b - base) < 0.004 && root === baseText) return;
    base = b;
    baseText = root;
    write();
  }
)JS";

const char kLookScript3[] = R"JS(
  // ---- the page changes
  function attach(r) {
    var have = [].slice.call(r.adoptedStyleSheets), want = r === document ? [sheet, own] : [sheet];
    if (want.every(function (s) { return have.indexOf(s) >= 0; })) return;
    r.adoptedStyleSheets = have.filter(function (s) { return want.indexOf(s) < 0; }).concat(want);
  }
  function watch(root) {
    var o = new MutationObserver(function (records) {
      var list = [], n = 0;
      for (var i = 0; i < records.length; i++) {
        var r = records[i], el = r.target;
        if (r.type === 'childList') {
          for (var k = 0; k < r.addedNodes.length; k++) if (r.addedNodes[k].nodeType === 1) under(r.addedNodes[k], 4000, list);
        } else if (el === document.documentElement || el === document.body) {
          if (r.attributeName !== 'style') again(); else list.push(el);
        } else if (r.attributeName === 'style' && !/color|background|fill|--/.test(el.getAttribute('style') || '')) continue;
        else if (n++ < 60) under(el, 200, list);
      }
      if (list.length) add(Array.from(new Set(list)));
    });
    o.observe(root, { childList: true, subtree: true, attributes: true,
      attributeFilter: ['class', 'style', 'data-theme', 'data-color-mode', 'data-bs-theme', 'aria-selected', 'aria-current', 'disabled'] });
    watchers.push(o);
  }
  function adopt(root) {
    if (roots.length > 800 || roots.indexOf(root) >= 0) return;
    roots.push(root);
    attach(root);
    watch(root);
    add(under(root, 4000));
  }
  var later = 0;
  function again() {
    clearTimeout(later);
    later = setTimeout(function () { if (on && (C || F)) roots.forEach(function (r) { add(under(r, 20000)); }); }, 60);
  }
  // What :hover and :focus change is measured anew, before it is painted.
  var lit = [];
  function state(e) {
    if (!on || !C || held) return;
    var t = e.composedPath ? e.composedPath()[0] : e.target, now = [];
    if (!t || t.nodeType !== 1) return;
    for (var el = t, i = 0; el && i < 7 && el !== document.body; el = parentOf(el), i++) {
      now.push(el);
      if (i < 3 && el.childElementCount && el.childElementCount < 12) under(el, 24, now);
    }
    var list = Array.from(new Set(lit.concat(now))).filter(function (x) { return rec.has(x); });
    lit = now;
    if (list.length < 160) measure(list);
  }
  function loaded(e) { if (e.target && e.target.tagName === 'LINK') again(); }
  function listen(f) {
    ['pointerover', 'focusin', 'focusout', 'change'].forEach(function (n) { f.call(window, n, state, { capture: true, passive: true }); });
    f.call(document, 'load', loaded, true);
    f.call(document, 'DOMContentLoaded', again);
    f.call(window, 'load', again);
  }

  function set(look) {
    var colors = look && look.c ? look.c.map(parse) : null, font = look && look.f || '', css = look && look.s || '';
    var more = (colors && !C) || (font && !F);
    C = colors;
    F = font;
    given.font = F.replace(/"/g, '');
    if (!look) {
      if (!on) return;
      on = false;
      watchers.forEach(function (o) { o.disconnect(); });
      roots.forEach(function (r) { r.adoptedStyleSheets = [].filter.call(r.adoptedStyleSheets, function (s) { return s !== sheet && s !== own; }); });
      roots = []; watchers = []; queue = []; at = 0;
      listen(removeEventListener);
      return;
    }
    if (!sheet) { sheet = new CSSStyleSheet({ media: 'screen' }); own = new CSSStyleSheet(); }
    write();
    if (ownText !== css) {                   // (in a layer too: there !important beats the colours above)
      ownText = css;
      own.replaceSync(css ? css + '\n@layer lyra-own{' + css + '\n}' : '');
      if (on) again();
    }
    if (!on) {
      on = true;
      listen(addEventListener);
      roots.push(document);
      attach(document);
      more = true;
    }
    if (!(C || F)) return;
    if (!watchers.length) watch(document);
    if (more) roots.slice().forEach(function (r) { add(under(r, 20000)); });
  }
  if (Object.prototype.hasOwnProperty.call(R, h)) set(R[h]);
  Object.defineProperty(window, '__lyraLook', { value: function (look, hold) {
    if (hold === undefined) { set(look); return; }
    held = !!hold;
    if (sheet) sheet.disabled = own.disabled = held;
  } });
})(%RULES%);)JS";
