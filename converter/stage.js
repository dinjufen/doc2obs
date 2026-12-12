(async () => {
  const m = window.__DOC2H5_MANIFEST__;
  const args = new URLSearchParams(location.hash.slice(1));
  const preview = args.has('page');
  const n = Number(args.get('page')) - 1;
  const step = Number(args.get('step'));
  const send = (type, value) => window.doc2obsEvent(type, JSON.stringify(value));
  const owners = new WeakMap();
  const active = new Set();
  function event(el, type) {
    const page = owners.get(el) ?? Number(el.closest('[data-page]')?.dataset.page) + 1;
    if (el.localName === 'video' && navigator.platform.startsWith('Mac')) {
      send('videoActive', [...active].some(v => v.localName === 'video' &&
        v.isConnected && !v.paused && !v.ended));
    }
    send('media', {event:type, page, id:el.dataset.media ?? '', kind:el.localName, time:el.currentTime});
  }
  let mix;
  if (!preview && m.pages.some(p => /<(audio|video)\b/i.test(p.html))) {
    const mac = navigator.platform.startsWith('Mac');
    const sources = new Map();
    let graph, idleTimer;
    const open = () => {
      // On macOS use the CEF-intercepted output as the clock. A silent
      // destination can be throttled in a background helper process.
      const sink = mac ? {latencyHint:0.02} : {sinkId:{type:'none'}};
      const ctx = new AudioContext({sampleRate:48000, ...sink});
      const input = ctx.createGain();
      const g = {ctx, input, used:0};
      graph = g;
      return ctx.audioWorklet.addModule('./audio-worklet.js').then(() => {
        if (graph !== g) return;
        const node = new AudioWorkletNode(ctx,'document-mixer', {
          channelCount:2, channelCountMode:'explicit',
          outputChannelCount:[2], processorOptions:{clockOutput:mac}
        });
        g.node = node;
        input.connect(node);
        node.connect(ctx.destination);
        // The Mac output clock renders a buffer ahead of presentation.
        // Account for that lead up to the span already in this PCM block.
        // A sinkless context has no device queue.
        const lead = mac ? Math.min(ctx.baseLatency, 1024 / ctx.sampleRate) : 0;
        node.port.onmessage = ({data}) => {
          if (graph === g) window.doc2obsEvent('pcm',data.samples,data.frame,
            Math.max(data.frame / ctx.sampleRate, ctx.currentTime - lead));
        };
        node.onprocessorerror = () => {
          if (graph === g) send('error','Document audio processor stopped');
        };
      }).catch(err => {
        if (graph === g) throw err;
      });
    };
    const close = () => {
      const old = graph;
      graph = null;
      if (old.node) {
        old.node.port.close();
        old.node.disconnect();
      }
      old.input.disconnect();
      old.ctx.close().catch(() => {});
    };
    try {
      await open();
      send('mixer',true);
      mix = (el, playing) => {
        let src = sources.get(el);
        if (playing) {
          clearTimeout(idleTimer);
          if (!graph) open().catch(err => send('error',String(err)));
          if (!src) {
            src = graph.ctx.createMediaElementSource(el);
            sources.set(el, src);
            graph.used++;
          }
          src.connect(graph.input);
          if (graph.ctx.state === 'suspended') graph.ctx.resume();
        } else if (src) {
          src.disconnect();
          // MediaElementSource nodes can retain their media until the audio
          // context closes. Preserve the graph for paused or overlapping clips.
          if (!el.isConnected) {
            sources.delete(el);
            if (!sources.size) {
              // Reuse the worklet during rapid page changes but bound the
              // number of detached nodes retained by the browser.
              if (graph.used >= 8) close();
              else idleTimer = setTimeout(close, 750);
            }
          }
        }
      };
    } catch (err) {
      if (graph) close();
      send('warning','Using browser audio capture: ' + err);
    }
  }
  if (!preview) {
    for (const type of ['play','playing','pause','ended','seeking','seeked','error']) {
      document.addEventListener(type, e => {
        const el = e.target;
        if (!(el instanceof HTMLMediaElement)) return;
        owners.set(el,Number(el.closest('[data-page]')?.dataset.page) + 1);
        if (type === 'error' && el.error) send('warning', el.error.message);
        if (type === 'play') {
          active.add(el);
          mix?.(el, true);
        }
        if (type === 'ended' || type === 'pause' || type === 'error') mix?.(el,false);
        if (type === 'ended' || type === 'error') active.delete(el);
        event(el,type);
      },true);
    }
    // A detached slide is never reused. Release its decoder and media buffers
    // immediately, including paused and preloaded clips that never played.
    const release = el => {
      if (el.isConnected) return;
      el.pause();
      mix?.(el, false);
      if (active.delete(el)) event(el, 'stopped');
      el.removeAttribute('src');
      el.load();
    };
    new MutationObserver(records => {
      for (const record of records) for (const node of record.removedNodes) {
        if (node instanceof HTMLMediaElement) release(node);
        else if (node instanceof Element) node.querySelectorAll('video,audio').forEach(release);
      }
    }).observe(document.body,{childList:true,subtree:true});
  }
  const resume = Number(args.get('resume')) - 1;
  const start = Number.isInteger(resume) && m.pages[resume]
    ? {page: resume, step: Math.max(0, Math.min(step, m.pages[resume].steps || 0))}
    : {};
  const player = new Doc2H5.Player(document.getElementById('stage'), {
    manifest:m, fontData:window.__DOC2H5_FONTS__, autoAdvance:!preview, transitions:!preview,
    ...(preview ? {page:n,step:step < 0 ? m.pages[n].steps : step} : start),
  });
  await player.ready;
  if (preview) {
    window.previewPage = async (number, step) => {
      player.goto(number - 1, step < 0 ? m.pages[number - 1].steps : step);
      player.resize();
      await document.fonts.ready;
      await Promise.all([...document.images].map(i=>i.decode().catch(()=>{})));
      await new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)));
      send('snapshot',true);
    };
    await window.previewPage(n + 1,step);
    return;
  }
  function state() {
    const s = player.state;
    send('state',[s.page+1,s.pageCount,s.step,s.stepCount,Number(s.atEnd)]);
  }
  window.documentControl = (op,page,step) => {
    if (op === 'next') player.next();
    if (op === 'prev') player.prev();
    if (op === 'page') player.nextPage();
    if (op === 'goto') player.goto(page-1,step);
  };
  player.on('change',state);
  state();
  for (const warning of m.warnings) send('warning',warning);
})().catch(e=>window.doc2obsEvent('error',String(e)));
