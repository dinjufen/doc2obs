// Materialize production packages without pnpm links so the runtime can be moved or zipped.
import { cp, mkdir, readFile, writeFile, realpath, copyFile } from 'node:fs/promises';
import { dirname, join, resolve, basename } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createRequire } from 'node:module';
const root = fileURLToPath(new URL('../', import.meta.url));
const out = resolve(process.argv[2]);
const installed = new Map();
async function install(dir, name, parent) {
  const source = await realpath(dir);
  const pkg = JSON.parse(await readFile(join(source,'package.json')));
  const top = join(out,'converter/node_modules',name);
  const dest = installed.has(top) && installed.get(top) !== source ? join(parent,'node_modules',name) : top;
  if (installed.get(dest) === source) return;
  installed.set(dest,source);
  await mkdir(dirname(dest),{recursive:true});
  await cp(source,dest,{recursive:true,filter: p => p === source || !['node_modules','.git'].includes(basename(p))});
  for (const dep of Object.keys({...pkg.dependencies,...pkg.optionalDependencies})) {
    let current = source, path;
    while (current !== dirname(current)) {
      try { path = await realpath(join(current,'node_modules',dep)); break; } catch {}
      current = dirname(current);
    }
    if (path) await install(path,dep,dest);
    else if (!pkg.optionalDependencies?.[dep]) throw Error('Missing dependency '+dep);
  }
}
await install(join(root,'vendor/doc2h5/packages/core'),'@doc2h5/core',out);
// pdf.js checks for a literal trailing "/" before passing these local paths to fs.
const core = join(out,'converter/node_modules/@doc2h5/core/dist/index.js');
const source = await readFile(core,'utf8');
const paths = /(join\d*\(base, "(?:cmaps|standard_fonts|wasm)"\)) \+ sep/g;
if ([...source.matchAll(paths)].length !== 3) throw Error('Review Windows PDF resource paths after updating doc2h5');
await writeFile(core,source.replace(paths,'$1 + "/"'));
// Start on-enter effects on the first live slide. A still preview always seeks instantly.
const workspaceRequire = createRequire(join(root,'vendor/doc2h5/package.json'));
const tsupRequire = createRequire(workspaceRequire.resolve('tsup'));
const esbuild = tsupRequire('esbuild');
await esbuild.build({
  entryPoints:[join(root,'vendor/doc2h5/packages/player/src/global.ts')],
  outfile:join(out,'converter/node_modules/@doc2h5/player/dist/doc2h5-player.iife.js'),
  bundle:true, format:'iife',globalName:'Doc2H5',minify:true,
  plugins:[{name:'live-first-slide',setup(build){
    build.onLoad({filter:/[\\/]player\.ts$/},async args=>{
      const ts=await readFile(args.path,'utf8');
      const original='this.show(start, this.opts.step ?? 0, false)';
      if(!ts.includes(original))throw Error('Review live first slide behavior after updating doc2h5');
      return {contents:ts.replace(original,'this.show(start, this.opts.step ?? 0, this.opts.transitions)'),loader:'ts',resolveDir:dirname(args.path)};
    });
  }}],
});
await cp(join(root,'converter'),join(out,'converter'),{recursive:true});
await copyFile(process.execPath,join(out,process.platform === 'win32' ? 'node.exe' : 'node'));
