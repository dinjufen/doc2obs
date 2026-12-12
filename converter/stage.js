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
    send('media', {event:type, page, id:el.dataset.media ?? '', kind:el.localName, time:el.currentTime});
  }
  let mix;
  if (!preview && m.pages.some(p => /<(audio|video)\b/i.test(p.html))) {
    // No local speaker output. PCM comes directly from
    // the mixer's sample clock before browser output capture.
    let ctx;
    try {
      // The macOS silent sink can run below real time with small buffers.
      // The worklet emits silent output, so the default sink only supplies the clock.
      const sink = navigator.platform.startsWith('Mac') ? {latencyHint:0.02} : {sinkId:{type:'none'}};
      ctx = new AudioContext({sampleRate:48000, ...sink});
      await ctx.audioWorklet.addModule('./audio-worklet.js');
      const node = new AudioWorkletNode(ctx,'document-mixer', {
        channelCount:2, channelCountMode:'explicit'
      });
      node.connect(ctx.destination);
      node.port.onmessage = ({data}) => {
        window.doc2obsEvent('pcm',data.samples,data.frame,ctx.currentTime);
      };
      node.onprocessorerror = () => send('error','Document audio processor stopped');
      const sources = new WeakMap();
      mix = (el, playing) => {
        let src = sources.get(el);
        if (playing) {
          if (!src) {
            src = ctx.createMediaElementSource(el);
            sources.set(el, src);
          }
          src.connect(node);
          if (ctx.state === 'suspended') ctx.resume();
        } else {
          src?.disconnect();
        }
      };
      send('mixer',true);
    } catch (err) {
      await ctx?.close();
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
