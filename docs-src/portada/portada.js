    (() => {
      const $ = (s, d = document) => d.querySelector(s), $$ = (s, d = document) => [...d.querySelectorAll(s)];
      const raiz = document.documentElement;
      const quieto = matchMedia("(prefers-reduced-motion: reduce)").matches;
      const ahorro = navigator.connection && navigator.connection.saveData;

      // Tema claro u oscuro (se recuerda; el mismo que usan el manual y la tienda).
      $("#tema").addEventListener("click", () => {
        raiz.dataset.theme = raiz.dataset.theme === "dark" ? "light" : "dark";
        try { localStorage.setItem("cramion-theme", raiz.dataset.theme); } catch (e) {}
      });

      // Cabecera: transparente sobre la foto, solida al bajar o con el menu abierto.
      const cab = $("#cab"), menu = $("#menu"), panel = $("#menu-movil");
      const pinta = () => cab.classList.toggle("solida", scrollY > 40 || !panel.hidden);
      const abre = si => { panel.hidden = !si; menu.setAttribute("aria-expanded", String(si)); pinta(); };
      menu.addEventListener("click", () => abre(panel.hidden));
      $$("a", panel).forEach(a => a.addEventListener("click", () => abre(false)));
      addEventListener("keydown", e => { if (e.key === "Escape" && !panel.hidden) { abre(false); menu.focus(); } });
      addEventListener("scroll", pinta, { passive: true });
      pinta();

      // Videos: no se piden hasta que se ven, y se paran al salir de la pantalla. Con "reducir
      // movimiento" o ahorro de datos se queda la caratula y el boton los pone en marcha.
      const boton = v => $('.pausa[data-video="' + v.id + '"]');
      const pon = v => {
        if (!v.src) v.src = (matchMedia("(max-width: 700px)").matches && v.dataset.srcMovil) || v.dataset.src;
        v.play().then(() => boton(v).classList.remove("quieto"), () => boton(v).classList.add("quieto"));
      };
      const videos = $$("video");
      videos.forEach(v => {
        const b = boton(v);
        b.hidden = false;
        if (quieto || ahorro) { b.classList.add("quieto"); v.dataset.parado = "1"; }
        b.setAttribute("aria-label", b.classList.contains("quieto") ? "Reproducir el vídeo" : "Parar el vídeo");
        b.addEventListener("click", () => {
          const para = !v.paused;
          if (para) { v.pause(); v.dataset.parado = "1"; b.classList.add("quieto"); } else { delete v.dataset.parado; pon(v); }
          b.setAttribute("aria-label", para ? "Reproducir el vídeo" : "Parar el vídeo");
        });
      });
      const mira = () => {
        const o = new IntersectionObserver(l => l.forEach(e => {
          const v = e.target;
          if (e.isIntersecting) { if (!v.dataset.parado) pon(v); } else if (!v.paused) v.pause();
        }), { threshold: .15 });
        videos.forEach(v => o.observe(v));
        // La caratula de los de abajo, un poco antes de llegar a ellos.
        const c = new IntersectionObserver(l => l.forEach(e => { if (e.isIntersecting) { e.target.poster = e.target.dataset.caratula; c.unobserve(e.target); } }), { rootMargin: "900px 0px" });
        videos.filter(v => v.dataset.caratula).forEach(v => c.observe(v));
      };
      if (document.readyState === "complete") mira(); else addEventListener("load", mira, { once: true });

      // Antes y ahora.
      $$(".compara input").forEach(i => i.addEventListener("input", () => i.parentElement.style.setProperty("--x", i.value + "%")));

      // Modos del editor: pestanas con el raton o con las flechas.
      const pestanas = $$('.pestanas [role="tab"]');
      const elige = (b, foco) => {
        pestanas.forEach(x => {
          const si = x === b;
          x.setAttribute("aria-selected", String(si)); x.tabIndex = si ? 0 : -1;
          document.getElementById(x.getAttribute("aria-controls")).hidden = !si;
        });
        if (foco) b.focus();
      };
      pestanas.forEach((b, n) => {
        b.addEventListener("click", () => elige(b));
        b.addEventListener("keydown", e => {
          const d = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
          if (d) { e.preventDefault(); elige(pestanas[(n + d + pestanas.length) % pestanas.length], true); }
        });
      });

      // Galeria y filas de fotos: foto grande, con flechas.
      const visor = $("#visor"), fotos = $$(".ampliar");
      let cual = 0;
      const ensena = n => {
        cual = (n + fotos.length) % fotos.length;
        const b = fotos[cual], img = $("#visor-img");
        img.src = b.dataset.grande;
        img.alt = $("img", b).alt;
        $("#visor-pie").textContent = b.nextElementSibling.textContent;
      };
      fotos.forEach((b, n) => b.addEventListener("click", () => { ensena(n); visor.showModal(); }));
      $("#visor-antes").addEventListener("click", () => ensena(cual - 1));
      $("#visor-despues").addEventListener("click", () => ensena(cual + 1));
      $("#visor-cierra").addEventListener("click", () => visor.close());
      $("#visor-img").addEventListener("click", () => visor.close());
      visor.addEventListener("keydown", e => { if (e.key === "ArrowLeft") ensena(cual - 1); if (e.key === "ArrowRight") ensena(cual + 1); });

      // Enlaces a una version anterior (#novedades-17...): abre su desplegable.
      const ancla = () => {
        if (!/^#novedades-\d+$/.test(location.hash)) return;
        const d = document.getElementById(location.hash.slice(1));
        if (d && d.tagName === "DETAILS") { d.open = true; d.scrollIntoView(); }
      };
      ancla();
      addEventListener("hashchange", ancla);

      // Buscador: el mismo indice que el manual, que se pide al tocar la casilla.
      const caja = $("#busca"), res = $("#busca-res");
      const llano = s => s.toLowerCase().normalize("NFD").replace(/[\u0300-\u036f]/g, "");
      let pedido;
      const indice = () => pedido || (pedido = new Promise((ok, mal) => {
        const s = document.createElement("script");
        s.src = "manual/search.js"; s.onload = () => ok(window.CRAMION_SEARCH || []); s.onerror = mal;
        document.head.append(s);
      }).then(l => l.map(x => ({ x, t: llano(x.t), todo: llano(x.t + " " + x.g + " " + (x.d || "")) }))));
      const busca = async () => {
        const q = llano(caja.value.trim());
        if (q.length < 2) { res.hidden = true; return; }
        const l = await indice().catch(() => []);
        if (llano(caja.value.trim()) !== q) return;
        const p = q.split(/\s+/).filter((w, i, l) => l.length < 2 || !/^(a|al|con|de|del|el|en|la|las|los|para|por|un|una|y)$/.test(w));
        const nota = e => (e.t === q ? 100 : e.t.startsWith(q) ? 60 : e.t.includes(q) ? 30 : 0) + (e.x.d ? 12 : 0) - (e.x.c ? 6 : 0) - e.t.length / 50;
        const sale = l.filter(e => p.every(w => e.todo.includes(w))).sort((a, b) => nota(b) - nota(a)).slice(0, 9);
        res.replaceChildren(...sale.map(({ x }) => {
          const li = document.createElement("li"), a = document.createElement("a"), b = document.createElement("b"), g = document.createElement("span");
          a.href = "manual/" + x.u; b.textContent = x.t; g.textContent = x.g;
          a.append(b, g); li.append(a);
          return li;
        }));
        if (!sale.length) { const li = document.createElement("li"); li.className = "nada"; li.textContent = "Nada con ese nombre. Prueba con una palabra más corta."; res.append(li); }
        res.hidden = false;
      };
      caja.addEventListener("focus", () => indice().catch(() => {}), { once: true });
      caja.addEventListener("input", busca);
      $(".busca").addEventListener("submit", e => { e.preventDefault(); const a = $("a", res); if (a && !res.hidden) location.href = a.href; });
      $(".busca").addEventListener("keydown", e => {
        const l = $$("a", res), i = l.indexOf(document.activeElement);
        if (e.key === "Escape") { res.hidden = true; caja.focus(); }
        if (e.key === "ArrowDown" && l.length) { e.preventDefault(); l[Math.min(i + 1, l.length - 1)].focus(); }
        if (e.key === "ArrowUp" && l.length) { e.preventDefault(); if (i <= 0) caja.focus(); else l[i - 1].focus(); }
      });
      addEventListener("click", e => { if (!e.target.closest(".busca")) res.hidden = true; });

      $("#copia-sha").addEventListener("click", async e => {
        const b = e.currentTarget;
        try { await navigator.clipboard.writeText($("#sha").textContent.trim()); b.setAttribute("aria-label", "Copiado"); b.style.color = "var(--s)"; } catch (x) { getSelection().selectAllChildren($("#sha")); }
        setTimeout(() => { b.setAttribute("aria-label", "Copiar el SHA-256"); b.style.color = ""; }, 1600);
      });

      // Version: la escrita en portada.json; si GitHub contesta con otra mas nueva, esa.
      const escribe = v => {
        const f = new Date(v.fecha + "T12:00:00").toLocaleDateString("es-ES", { day: "numeric", month: "long", year: "numeric" });
        const x = { numero: v.numero, fecha: f, tamano: Math.round(v.bytes / 1e6) + " MB", sha256: v.sha256 };
        $$("[data-v]").forEach(e => { if (x[e.dataset.v]) e.textContent = x[e.dataset.v]; });
        if (v.sha256) $(".sha").hidden = false;
        $$("[data-v-href]").forEach(e => { if (v[e.dataset.vHref]) e.href = v[e.dataset.vHref]; });
      };
      const mayor = (a, b) => { a = a.split(".").map(Number); b = b.split(".").map(Number); for (let i = 0; i < 3; i++) if ((a[i] || 0) !== (b[i] || 0)) return (a[i] || 0) > (b[i] || 0); return false; };
      addEventListener("load", async () => {
        const base = window.CRAMION_VERSION;
        if (!base) return;
        try {
          let g = JSON.parse(localStorage.getItem("cramion-ultima") || "null");
          if (!g || Date.now() - g.cuando > 36e5) {
            const d = await (await fetch(base.api, { headers: { Accept: "application/vnd.github+json" } })).json();
            const z = (d.assets || []).find(a => a.name === "Cramion-win64.zip");
            if (!z || !/^v?\d+(\.\d+)*$/.test(d.tag_name)) return;
            g = { cuando: Date.now(), numero: d.tag_name.replace(/^v/, ""), fecha: d.published_at.slice(0, 10), bytes: z.size, sha256: (z.digest || "").replace("sha256:", ""), windows: z.browser_download_url, notas: d.html_url };
            localStorage.setItem("cramion-ultima", JSON.stringify(g));
          }
          if (mayor(g.numero, base.numero) || (!base.bytes && g.numero === base.numero)) escribe({ ...base, ...g });
        } catch (e) { /* sin red o sin permiso: se queda la escrita */ }
      });
    })();