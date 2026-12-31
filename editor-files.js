'use strict';

function installWormeditBrowserFiles(module, report) {
  const FS = module.FS;
  const picker = document.getElementById('browser-picker');
  const input = document.getElementById('browser-upload');
  const folder = document.getElementById('browser-folder');
  const destination = document.getElementById('browser-destination');
  const entry = document.getElementById('browser-entry');
  const confirm = document.getElementById('browser-confirm');
  const maxFile = 64 * 1024 * 1024, maxTotal = 256 * 1024 * 1024, maxFiles = 4096;
  let pending, sequence = 0, importedBytes = 0;
  let interacted = false;
  let dropping = false;
  module.canvas.addEventListener('pointerdown', () => { interacted = true; });
  module.canvas.addEventListener('keydown', () => { interacted = true; });
  window.addEventListener('beforeunload', event => {
    if (interacted || importedBytes) { event.preventDefault(); event.returnValue = ''; }
  });
  FS.mkdirTree('/imports');
  FS.mkdirTree('/outputs');

  function relativePath(name) {
    const parts = name.replaceAll('\\', '/').split('/');
    if (!name || name.startsWith('/') || parts.some(part => part === '..' || part.includes(':') || part.includes('\0')))
      throw new Error('Unsafe archive or file path. Current project unchanged.');
    return parts.filter(part => part && part !== '.').join('/');
  }

  function complete(paths, error) {
    if (!pending) return;
    const token = pending.token;
    pending = null;
    picker.hidden = true;
    module.ccall('wormedit_browser_dialog_complete', null, ['number', 'string', 'number'],
      [token, error || JSON.stringify(paths), error ? -1 : 1]);
    module.canvas.focus();
    if (error) report(error, 'failed');
  }

  function showDialog(token, kind, location, multiple) {
    if (pending) {
      module.ccall('wormedit_browser_dialog_complete', null, ['number', 'string', 'number'],
        [token, 'Finish the current browser file operation first.', -1]);
      return;
    }
    pending = {token, kind, multiple};
    picker.hidden = false;
    input.value = '';
    input.disabled = false;
    folder.checked = false;
    input.webkitdirectory = false;
    entry.hidden = true;
    entry.replaceChildren();
    destination.value = location.split(/[\\/]/).pop() || (kind === 2 ? 'export' : 'Untitled.wormedit');
    document.getElementById('picker-title').textContent = kind === 0 ? 'Open in editor' :
      kind === 1 ? 'Save / export to browser workspace' : 'Choose a browser output folder';
    document.getElementById('upload-label').hidden = kind !== 0;
    document.getElementById('folder-label').hidden = kind !== 0;
    document.getElementById('destination-label').hidden = kind === 0;
    confirm.hidden = kind === 0;
  }

  function chooseEntry(paths) {
    if (pending.multiple) return complete(paths);
    const native = paths.filter(path => /\.wormedit$/i.test(path));
    const charts = paths.filter(path => /\.(bms|bme|bml|pms|bmson|sm|ssc|osu)$/i.test(path));
    const choices = native.length ? native : charts.length ? charts : paths;
    if (choices.length === 1) return complete(choices);
    entry.replaceChildren(...choices.map(path => new Option(path.replace(/^\/imports\/selection-\d+\//, ''), path)));
    entry.hidden = false;
    confirm.hidden = false;
    report('Choose which project or chart to open. All selected companion files are available.', 'ready');
  }

  function discardStagedTree(directory) {
    for (const name of FS.readdir(directory)) {
      if (name === '.' || name === '..') continue;
      const path = directory + '/' + name;
      if (FS.isDir(FS.stat(path).mode)) discardStagedTree(path);
      else FS.unlink(path);
    }
    FS.rmdir(directory);
  }

  async function stageFiles(files, isCurrent, {expandArchives = true} = {}) {
    if (!files.length) return [];
    const extracted = Object.create(null);
    let total = 0;
    for (const file of files) {
      if (file.size > maxFile) throw new Error('A selected file exceeds 64 MiB. Current project unchanged.');
      const bytes = new Uint8Array(await file.arrayBuffer());
      if (!isCurrent()) return [];
      if (expandArchives && /\.zip$/i.test(file.name)) {
        const seen = new Set();
        const archive = fflate.unzipSync(bytes, {filter: item => {
          const name = relativePath(item.name);
          if (seen.has(name) || seen.size >= maxFiles) throw new Error('Duplicate path or too many ZIP entries.');
          seen.add(name);
          total += item.originalSize;
          if (item.originalSize > maxFile || total > maxTotal) throw new Error('ZIP exceeds the browser upload budget.');
          return !item.name.endsWith('/');
        }});
        for (const [name, data] of Object.entries(archive)) {
          const path = relativePath(name);
          if (extracted[path]) throw new Error('Duplicate upload path: ' + path);
          extracted[path] = data;
        }
      } else {
        const path = relativePath(file.webkitRelativePath || file.name);
        if (extracted[path]) throw new Error('Duplicate upload path: ' + path);
        extracted[path] = bytes;
        total += bytes.length;
      }
      if (Object.keys(extracted).length > maxFiles || total > maxTotal || importedBytes + total > maxTotal)
        throw new Error('Browser upload budget exceeded (256 MiB / 4096 files). Download and reload to begin a new session.');
    }
    const root = '/imports/selection-' + (++sequence);
    FS.mkdir(root);
    const paths = [];
    try {
      for (const [relative, bytes] of Object.entries(extracted)) {
        const path = root + '/' + relative;
        FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
        FS.writeFile(path, bytes);
        paths.push(path);
      }
    } catch (error) {
      discardStagedTree(root);
      throw error;
    }
    importedBytes += total;
    return paths;
  }

  async function upload(files) {
    if (!pending || !files.length) return;
    const request = pending;
    input.disabled = true;
    try {
      const paths = await stageFiles(files, () => pending === request);
      if (pending === request) chooseEntry(paths);
    } catch (error) { if (pending === request) complete([], String(error)); }
    finally { if (pending === request) input.disabled = false; }
  }

  function captureCanvasFileDrag(event) {
    if (!dropping && !event.dataTransfer?.types.includes('Files')) return false;
    event.preventDefault();
    event.stopImmediatePropagation();
    return true;
  }

  function sendDrop(x, y, paths) {
    return module.ccall('wormedit_browser_drop_files', 'boolean', ['number', 'number', 'string'],
      [x, y, paths === null ? null : JSON.stringify(paths)]);
  }

  async function dropOnCanvas(event) {
    if (!captureCanvasFileDrag(event) || dropping) return;
    const files = [...event.dataTransfer.files];
    if (!files.length) return;
    const {left, top} = module.canvas.getBoundingClientRect();
    const x = event.clientX - left, y = event.clientY - top;
    if (!sendDrop(x, y, null)) {
      report('Could not start the file drop. Try again.', 'failed');
      return;
    }
    dropping = true;
    let paths = [];
    try {
      paths = await stageFiles(files, () => dropping, {expandArchives: false});
    } catch (error) {
      report(String(error), 'failed');
    } finally {
      if (!sendDrop(x, y, paths)) report('Could not finish the file drop. Try again.', 'failed');
      else if (paths.length) report('Dropped files are available in the temporary workspace.', 'ready');
      dropping = false;
    }
  }

  function downloadBytes(bytes, name) {
    const url = URL.createObjectURL(new Blob([bytes], {type: 'application/zip'}));
    const anchor = document.createElement('a');
    anchor.href = url; anchor.download = name; anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }

  function downloadTree(roots, name) {
    const archive = Object.create(null);
    let total = 0;
    function collect(directory, prefix) {
      for (const name of FS.readdir(directory)) {
        if (name === '.' || name === '..') continue;
        if (name.includes('.wormedit-tmp-') || name.startsWith('.wormedit-slice-stage-')) continue;
        const path = directory + '/' + name, relative = prefix + name;
        if (FS.isDir(FS.stat(path).mode)) collect(path, relative + '/');
        else {
          const bytes = FS.readFile(path);
          total += bytes.length;
          if (total > maxTotal || Object.keys(archive).length >= maxFiles)
            throw new Error('Download exceeds the browser ZIP budget. Session files remain available.');
          archive[relative] = bytes;
        }
      }
    }
    for (const [root, prefix] of roots) collect(root, prefix);
    downloadBytes(fflate.zipSync(archive, {level: 1}), name);
    report('ZIP download requested. Confirm completion in your browser; the workspace is temporary.', 'ready');
  }

  function downloadProject(path) {
    try { downloadTree([[path.slice(0, path.lastIndexOf('/')), '']], path.split('/').pop().replace(/\.wormedit$/i, '') + '.zip'); }
    catch (error) { report('Download failed: ' + String(error), 'failed'); }
  }

  function downloadFile(path) {
    try { downloadBytes(FS.readFile(path), path.split('/').pop()); }
    catch (error) { report('Download failed: ' + String(error), 'failed'); }
  }

  input.addEventListener('change', () => upload([...input.files]));
  // SDL's stock browser drop handler ends the drag before its async reads finish.
  for (const event of ['dragover', 'dragleave', 'dragend'])
    module.canvas.addEventListener(event, captureCanvasFileDrag, {capture: true});
  module.canvas.addEventListener('drop', dropOnCanvas, {capture: true});
  folder.addEventListener('change', () => { input.value = ''; input.webkitdirectory = folder.checked; });
  document.getElementById('browser-cancel').addEventListener('click', () => complete([]));
  confirm.addEventListener('click', () => {
    if (!pending) return;
    if (pending.kind === 0) return complete([entry.value]);
    try {
      const name = relativePath(destination.value.trim());
      if (!name || name.includes('/')) throw new Error('Enter a filename or folder name, without path separators.');
      const root = '/outputs/save-' + (++sequence);
      FS.mkdirTree(root);
      const path = root + '/' + name;
      if (pending.kind === 2) FS.mkdirTree(path);
      complete([path]);
    } catch (error) { report(String(error), 'failed'); }
  });
  function downloadWorkspace() {
    try { downloadTree([['/outputs', 'outputs/'], ['/imports', 'imports/']], 'wormedit-workspace.zip'); }
    catch (error) { report(String(error), 'failed'); }
  }
  // The one-time "this workspace is temporary" notice is remembered per browser. Storage can be
  // blocked (private windows, site settings), in which case the notice simply shows every time.
  const noticeKey = 'wormedit.browserWorkspaceNotice';
  function noticeDismissed() {
    try { return localStorage.getItem(noticeKey) === '1'; } catch { return false; }
  }
  function dismissNotice() {
    try { localStorage.setItem(noticeKey, '1'); } catch { /* shown again next time */ }
  }
  function revealLink(id) {
    const link = document.getElementById(id);
    const bar = document.getElementById('browser-status-bar');
    bar.hidden = false;
    document.getElementById('browser-status').hidden = document.getElementById('browser-status').dataset.state === 'ready';
    link.hidden = false;
    link.focus();
    return link;
  }

  function showNativeDownloads() {
    const link = revealLink('browser-native-downloads');
    if (navigator.userActivation?.isActive) link.click();
  }

  module.browserFiles = {
    showDialog, downloadProject, downloadFile, showManual: () => revealLink('browser-manual'),
    showNativeDownloads, stageFiles, downloadWorkspace, noticeDismissed, dismissNotice,
  };
}
