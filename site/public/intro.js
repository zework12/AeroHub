/* Заставка семейства zework: знак сайта появляется посередине, справа
   выезжает название, и вся надпись улетает на место логотипа в шапке.
   Общая для всех *.zework.ru. Логотип берётся из шапки (data-logo у тега
   script, по умолчанию .zw-logo), поэтому заставка всегда точно совпадает
   с ним. Один раз за сессию; при prefers-reduced-motion не показывается.
   Класс zw-intro-on ставит маленький скрипт в <head> — до первой отрисовки. */
(function () {
  var root = document.documentElement;
  var me = document.currentScript;
  var SEL = (me && me.getAttribute('data-logo')) || '.zw-logo';
  if (!root.classList.contains('zw-intro-on')) return;

  var css = document.createElement('style');
  css.textContent =
    '.zw-intro{position:fixed;inset:0;z-index:101;display:flex;align-items:center;justify-content:center;background:#05060a;pointer-events:none}' +
    '.zw-intro__g{position:relative;margin:0!important;transform-origin:50% 50%;white-space:nowrap}' +
    '.zw-intro__txt{display:block;overflow:hidden;width:0;padding:.14em 0}' +
    '.zw-intro__in,.zw-intro__in span{display:inline-block;white-space:pre}';
  document.head.appendChild(css);

  function done() {
    root.classList.remove('zw-intro-on');
    try { sessionStorage.setItem('zw-intro', '1'); } catch (e) {}
  }

  function run() {
    if (!root.classList.contains('zw-intro-on')) return;
    var logo = document.querySelector(SEL);
    if (!logo || !document.body.animate) return done();
    logo.style.visibility = 'hidden';
    var gap = parseFloat(getComputedStyle(logo).columnGap) || 10;
    var K = Math.min(3.4, (innerWidth * 0.78) / Math.max(logo.offsetWidth, 1));

    // копия логотипа: знак + название, разобранное на буквы
    var g = logo.cloneNode(true);
    g.removeAttribute('href'); g.removeAttribute('id'); g.setAttribute('tabindex', '-1');
    g.classList.add('zw-intro__g');
    g.style.visibility = 'visible';
    g.style.gap = '0'; g.style.columnGap = '0';
    var mark = g.firstElementChild;
    var text = '';
    Array.prototype.slice.call(g.childNodes).forEach(function (n) {
      if (n.nodeType === 3) { text += n.textContent; g.removeChild(n); }
    });
    text = text.trim();
    var txt = document.createElement('span'); txt.className = 'zw-intro__txt';
    var inner = document.createElement('span'); inner.className = 'zw-intro__in';
    text.split('').forEach(function (ch) {
      var s = document.createElement('span'); s.textContent = ch; inner.appendChild(s);
    });
    txt.appendChild(inner); g.appendChild(txt);

    var ov = document.createElement('div');
    ov.className = 'zw-intro';
    ov.setAttribute('aria-hidden', 'true');
    ov.appendChild(g);
    // в <html>, а не в <body>: у некоторых сайтов тело плавно проявляется и спрятало бы заставку
    var bs = getComputedStyle(document.body);
    ov.style.fontFamily = bs.fontFamily; ov.style.color = bs.color;
    root.appendChild(ov);
    g.style.transform = 'scale(' + K + ')';
    var textW = inner.getBoundingClientRect().width / K + 1;

    var E = 'cubic-bezier(.2, .7, .2, 1)';
    var E2 = 'cubic-bezier(.7, 0, .2, 1)';
    var opt = function (d, delay, ease) { return { duration: d, delay: delay || 0, easing: ease || E, fill: 'both' }; };

    // 1. знак появляется; линии внутри него (если это рисунок) прорисовываются
    if (mark) {
      mark.animate([{ opacity: 0, transform: 'scale(.82)', filter: 'blur(4px)' }, { opacity: 1, transform: 'none', filter: 'blur(0)' }], opt(560));
      var paths = mark.querySelectorAll ? mark.querySelectorAll('path') : [];
      for (var p = 0; p < paths.length; p++) {
        var st = getComputedStyle(paths[p]);
        if (st.stroke === 'none' || parseFloat(st.strokeWidth) === 0) continue;
        paths[p].setAttribute('pathLength', '1');
        paths[p].style.strokeDasharray = '1';
        paths[p].animate([{ strokeDashoffset: 1 }, { strokeDashoffset: 0 }], opt(640, 180, E2));
      }
    }

    // 2. справа выезжает название
    var t2 = 820;
    txt.animate([{ width: '0px', marginLeft: '0px' }, { width: textW + 'px', marginLeft: gap + 'px' }], opt(640, t2, E2));
    var L = inner.children;
    for (var i = 0; i < L.length; i++) {
      L[i].animate([{ opacity: 0, transform: 'translateY(.3em)' }, { opacity: 1, transform: 'none' }], opt(420, t2 + 140 + i * 50));
    }

    // 3. надпись улетает в шапку, фон растворяется
    var t3 = t2 + 640 + 140 + L.length * 50 + 260;
    setTimeout(function () {
      var a = g.getBoundingClientRect();
      var b = logo.getBoundingClientRect();
      var dx = (b.left + b.width / 2) - (a.left + a.width / 2);
      var dy = (b.top + b.height / 2) - (a.top + a.height / 2);
      var fly = g.animate([{ transform: 'translate(0px,0px) scale(' + K + ')' }, { transform: 'translate(' + dx + 'px,' + dy + 'px) scale(1)' }], opt(760, 0, E2));
      ov.animate([{ backgroundColor: 'rgba(5,6,10,1)' }, { backgroundColor: 'rgba(5,6,10,0)' }], opt(700, 120));
      setTimeout(done, 380);
      fly.onfinish = function () {
        logo.style.visibility = 'visible';
        ov.animate([{ opacity: 1 }, { opacity: 0 }], opt(160)).onfinish = function () {
          ov.remove(); logo.style.visibility = '';
        };
      };
    }, t3);
  }

  var go = function () {
    var f = document.fonts && document.fonts.ready ? document.fonts.ready : Promise.resolve();
    Promise.race([f, new Promise(function (r) { setTimeout(r, 1200); })]).then(run, run);
  };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', go); else go();
})();
