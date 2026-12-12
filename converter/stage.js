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
  if (!preview) {
    for (const type of ['play','playing','pause','ended','seeking','seeked','error']) {
      document.addEventListener(type, e => {
        const el = e.target;
        if (!(el instanceof HTMLMediaElement)) return;
        owners.set(el,Number(el.closest('[data-page]')?.dataset.page) + 1);
        if (type === 'play') active.add(el);
        if (type === 'ended') active.delete(el);
        event(el,type);
      },true);
    }
    new MutationObserver(() => {
      for (const el of active) if (!el.isConnected) {
        el.pause(); event(el,'stopped'); active.delete(el);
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
