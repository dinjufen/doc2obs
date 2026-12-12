import { convertFile } from '@doc2h5/core';
import { readFile, writeFile, access, mkdir, mkdtemp, rename, rm, copyFile } from 'node:fs/promises';
import { createReadStream } from 'node:fs';
import { basename, dirname, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { createHash } from 'node:crypto';
const [input, output, cache] = process.argv.slice(2);
if (basename(input) === 'stage.html') {
  await access(input);
  await access(join(input, '..', 'manifest.json'));
  await writeFile(output, pathToFileURL(input).href);
  process.exit(0);
}
await mkdir(cache,{recursive:true});
const stage = await readFile(new URL('./stage.js',import.meta.url));
const mixer = await readFile(new URL('./audio-worklet.js',import.meta.url));
const hash = createHash('sha256').update('doc2obs-2:383db936').update(stage).update(mixer).update(basename(input));
for await (const chunk of createReadStream(input)) hash.update(chunk);
const key = hash.digest('hex');
const bundle = join(cache,key);
const entry = join(bundle,'stage.html');
try { await access(entry); } catch {
  // The SDK owns the output directory even when the converter is killed mid-write.
  const tmp = await mkdtemp(join(dirname(output),'build-'));
  try {
    const m = await convertFile(input,tmp,{onProgress: value => {
      process.stdout.write('doc2obs-progress '+JSON.stringify(value)+'\n');
    }});
    if (!m.pages.length) throw Error('Empty document');
    await copyFile(new URL('./stage.js',import.meta.url),join(tmp,'stage.js'));
    await writeFile(join(tmp,'audio-worklet.js'), mixer);
    const html = `<!doctype html><meta charset="utf-8"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'self'; img-src 'self' data:; font-src 'self' data:; media-src 'self' data:; style-src 'unsafe-inline'; object-src 'none'; base-uri 'none'"><style>html,body,#stage{margin:0;height:100%;overflow:hidden;background:black}</style><div id="stage"></div><script src="manifest.js"></script>${m.fonts?.length?'<script src="fonts.js"></script>':''}<script src="assets/doc2h5-player.js"></script><script src="stage.js"></script>`;
    await writeFile(join(tmp,'stage.html'),html);
    try { await rename(tmp,bundle); } catch (err) { await access(entry).catch(()=>{throw err;}); }
  } finally { await rm(tmp,{recursive:true,force:true}); }
}
await writeFile(output,entry);
