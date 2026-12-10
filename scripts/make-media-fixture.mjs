import { readFile, writeFile, mkdtemp, rm } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const require = createRequire(new URL('../vendor/doc2h5/package.json', import.meta.url));
const JSZip = require('jszip');
const output = process.argv[2];
if (!output) throw Error('Pass an output PPTX path. Add --audio-only for an embedded audio object.');
const audioOnly = process.argv.includes('--audio-only');
const builder = fileURLToPath(new URL('../vendor/doc2h5/test/fixtures/build-fixtures.mjs', import.meta.url));
function run(command,args) {
  const r = spawnSync(command,args,{stdio:'inherit'});
  if (r.error) throw r.error;
  if (r.status !== 0) throw Error(command+' failed');
}
run(process.execPath,[builder]);
const zip = await JSZip.loadAsync(await readFile(new URL('../vendor/doc2h5/test/fixtures/animations.pptx', import.meta.url)));
if (!zip.file('ppt/media/media1.mp4')) throw Error('FFmpeg is required to generate the fixture');
const temp = await mkdtemp(join(tmpdir(),'doc2obs-fixture-'));
try {
  const media = join(temp,audioOnly?'tone.m4a':'tone.mp4');
  const video = audioOnly ? [] : ['-f','lavfi','-i','testsrc=duration=3:size=320x240:rate=24'];
  const codec = audioOnly ? [] : ['-c:v','libx264','-pix_fmt','yuv420p'];
  run('ffmpeg',['-loglevel','error',...video,'-f','lavfi','-i','sine=frequency=440:duration=3',...codec,'-c:a','aac','-y',media]);
  if (audioOnly) {
    for (const name of ['[Content_Types].xml','ppt/slides/slide5.xml','ppt/slides/_rels/slide5.xml.rels']) {
      const xml = await zip.file(name).async('string');
      zip.file(name,xml.replaceAll('videoFile','audioFile').replaceAll('relationships/video','relationships/audio')
        .replaceAll('video/mp4','audio/mp4').replaceAll('Extension="mp4"','Extension="m4a"').replaceAll('media1.mp4','media1.m4a'));
    }
    zip.remove('ppt/media/media1.mp4');
  }
  zip.file(audioOnly?'ppt/media/media1.m4a':'ppt/media/media1.mp4',await readFile(media));
  await writeFile(output,await zip.generateAsync({type:'nodebuffer',compression:'DEFLATE'}));
} finally {await rm(temp,{recursive:true,force:true});}
