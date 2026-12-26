import React, { useEffect, useMemo, useState } from 'react';
import { FileJson, Link2, Plus, Trash2, AlertCircle, CheckCircle2, Download, RefreshCw } from 'lucide-react';

export interface JsonCatalogGame {
  id: string;
  title: string;
  description: string;
  coverUrl: string;
  downloadUrl: string;
  downloadOptions?: string[];
  executable: string;
  architecture: 'x64' | 'x86' | 'unknown';
  sizeBytes: number;
  sourceName: string;
  uploadDate: string;
}

interface CatalogSource {
  id: string;
  name: string;
  url: string;
  games: JsonCatalogGame[];
  loadedAt: string;
}

interface DownloadStatus {
  phase: string;
  done: number;
  total: number;
  error: string;
  message: string;
}

const STORAGE_KEY = 'xplay.json.catalog.sources.v1';

function safeText(value: unknown, fallback = ''): string {
  return typeof value === 'string' ? value.trim().slice(0, 2048) : fallback;
}
function safeHttpUrl(value: unknown): string {
  const raw = safeText(value);
  if (!raw) return '';
  try {
    const url = new URL(raw);
    return url.protocol === 'https:' || url.protocol === 'http:' ? url.toString() : '';
  } catch { return ''; }
}
function safeDownloadUri(value: unknown): string {
  const raw = safeText(value);
  if (!raw) return '';
  if (/^magnet:\?xt=urn:btih:[a-z0-9]{32,40}/i.test(raw)) return raw;
  return safeHttpUrl(raw);
}
function directArchiveUrl(value: unknown): string {
  const safe = safeHttpUrl(value);
  if (!safe) return '';
  try {
    const path = new URL(safe).pathname.toLowerCase();
    return /\.(zip|iso|img|bin)$/.test(path) ? safe : '';
  } catch { return ''; }
}
function readSize(value: unknown): number {
  if (typeof value === 'number' && Number.isFinite(value) && value > 0) return value;
  if (typeof value === 'string') {
    const match = value.trim().match(/^(\d+(?:\.\d+)?)\s*(gb|gib|mb|mib)?$/i);
    if (!match) return 0;
    const n = Number(match[1]);
    const unit = (match[2] || 'gb').toLowerCase();
    return Math.round(n * (unit.startsWith('m') ? 1024 * 1024 : 1024 * 1024 * 1024));
  }
  return 0;
}
function normalizeGame(raw: unknown, index: number, sourceName: string): JsonCatalogGame | null {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return null;
  const item = raw as Record<string, unknown>;
  const title = safeText(item.title ?? item.name ?? item.game);
  if (!title) return null;
  const architectureRaw = safeText(item.architecture ?? item.arch ?? item.platform).toLowerCase();
  const architecture: JsonCatalogGame['architecture'] =
    /^(x64|x86_64|amd64|64-bit)$/.test(architectureRaw) ? 'x64' :
    /^(x86|i386|i686|32-bit)$/.test(architectureRaw) ? 'x86' : 'unknown';
  const uris = Array.isArray(item.uris) ? item.uris.map(safeDownloadUri).filter(Boolean) : [];
  const genericUrl = safeHttpUrl(item.downloadUrl ?? item.download ?? item.url);
  const downloadOptions = Array.from(new Set([...uris, genericUrl].filter(Boolean)));
  const directUri = downloadOptions.map(directArchiveUrl).find(Boolean) || '';
  return {
    id: safeText(item.id ?? item.slug, title.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || String(index)),
    title,
    description: safeText(item.description ?? item.summary),
    coverUrl: safeHttpUrl(item.cover ?? item.coverUrl ?? item.image ?? item.poster),
    downloadUrl: directUri,
    downloadOptions,
    executable: safeText(item.executable ?? item.exe ?? item.launch),
    architecture,
    sizeBytes: readSize(item.sizeBytes ?? item.size ?? item.fileSize),
    sourceName,
    uploadDate: safeText(item.uploadDate),
  };
}
function extractGames(payload: unknown, fallbackName: string): { name: string; games: JsonCatalogGame[] } {
  if (!payload || typeof payload !== 'object') throw new Error('JSON inválido.');
  const data = payload as Record<string, unknown>;
  const sourceName = safeText(data.name, fallbackName) || fallbackName;
  // Hydra download-source schema: { name, downloads: [{ title, fileSize, uris, uploadDate }] }
  const hydraDownloads = Array.isArray(data.downloads) ? data.downloads : null;
  const root = Array.isArray(payload) ? payload : hydraDownloads ||
    (Array.isArray(data.games) ? data.games : Array.isArray(data.catalog) ? data.catalog :
      Array.isArray(data.items) ? data.items : null);
  if (!Array.isArray(root)) {
    throw new Error('Formato não reconhecido. Use o formato Hydra (name + downloads[]) ou um catálogo games[].');
  }
  const games = root.map((item, index) => normalizeGame(item, index, sourceName))
    .filter((item): item is JsonCatalogGame => Boolean(item));
  if (!games.length) throw new Error('Nenhum jogo válido foi encontrado no JSON.');
  return { name: sourceName, games };
}
function loadSavedSources(): CatalogSource[] {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? parsed.filter((x) => x && typeof x.id === 'string' && Array.isArray(x.games)) : [];
  } catch { return []; }
}
function formatSize(bytes: number): string {
  if (!bytes) return 'Tamanho não informado';
  return bytes >= 1024 ** 3 ? (bytes / 1024 ** 3).toFixed(1) + ' GB' : (bytes / 1024 ** 2).toFixed(0) + ' MB';
}

interface JsonSourcesProps {
  onAddToLibrary: (game: JsonCatalogGame) => void;
  libraryIds: string[];
}
export function JsonSources({ onAddToLibrary, libraryIds }: JsonSourcesProps) {
  const [sources, setSources] = useState<CatalogSource[]>(loadSavedSources);
  const [sourceUrl, setSourceUrl] = useState('');
  const [sourceName, setSourceName] = useState('');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [notice, setNotice] = useState('');
  const [filter, setFilter] = useState('');
  const [downloadGame, setDownloadGame] = useState('');
  const [downloadStatus, setDownloadStatus] = useState<DownloadStatus>({ phase: '', done: 0, total: 0, error: '', message: '' });
  const [hydraDirectory, setHydraDirectory] = useState<Array<{ name: string; url: string }>>([]);
  const [directoryBusy, setDirectoryBusy] = useState(false);
  const [directoryLoaded, setDirectoryLoaded] = useState(false);

  const allGames = useMemo(() => sources.flatMap((source) => source.games), [sources]);
  const visibleGames = allGames.filter((game) => game.title.toLowerCase().includes(filter.toLowerCase()));

  useEffect(() => {
    if (!downloadGame) return;
    let active = true;
    const poll = async () => {
      try {
        const response = await fetch('/api/status', { cache: 'no-store' });
        if (!response.ok) return;
        const status = await response.json();
        if (!active) return;
        const phase = safeText(status.download_phase);
        const errorText = safeText(status.last_error);
        const message = safeText(status.last_upload);
        setDownloadStatus({
          phase,
          done: Number(status.download_done) || 0,
          total: Number(status.download_total) || 0,
          error: errorText,
          message,
        });
        if (!phase && (errorText || message.includes('installed'))) setDownloadGame('');
      } catch { /* dashboard preview may not be connected to the Xbox host */ }
    };
    void poll();
    const timer = window.setInterval(poll, 1000);
    return () => { active = false; window.clearInterval(timer); };
  }, [downloadGame]);

  function persist(next: CatalogSource[]) {
    setSources(next);
    try { localStorage.setItem(STORAGE_KEY, JSON.stringify(next)); }
    catch { setError('Não foi possível salvar os catálogos neste dispositivo.'); }
  }
  function addSource(name: string, url: string, payload: unknown) {
    const parsed = extractGames(payload, name.trim() || 'Catálogo JSON');
    const source: CatalogSource = {
      id: (typeof crypto !== 'undefined' && 'randomUUID' in crypto) ? crypto.randomUUID() : String(Date.now()),
      name: parsed.name,
      url,
      games: parsed.games,
      loadedAt: new Date().toISOString(),
    };
    const next = [...sources.filter((entry) => !(url && entry.url === url)), source];
    persist(next);
    setNotice(parsed.games.length + ' jogos importados de ' + parsed.name + '.');
    setError('');
  }
  async function loadHydraDirectory() {
    setDirectoryBusy(true);
    setError('');
    try {
      const response = await fetch('https://api.hydralibrary.com/sources?page=1&limit=100', {
        headers: { Accept: 'application/json' },
        cache: 'no-store',
      });
      if (!response.ok) throw new Error('Hydra Library respondeu HTTP ' + response.status + '.');
      const payload = await response.json() as { sources?: unknown };
      if (!Array.isArray(payload.sources)) throw new Error('A resposta da Hydra não contém a lista sources.');
      const entries = payload.sources.flatMap((entry: unknown) => {
        if (!entry || typeof entry !== 'object') return [];
        const item = entry as Record<string, unknown>;
        const name = safeText(item.title ?? item.name, 'Fonte Hydra');
        const url = safeHttpUrl(item.url);
        if (!url || !url.toLowerCase().endsWith('.json')) return [];
        return [{ name, url }];
      });
      setHydraDirectory(entries);
      setDirectoryLoaded(true);
      setNotice(entries.length + ' fontes públicas encontradas na Hydra Library.');
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Não foi possível consultar a Hydra Library.');
    } finally {
      setDirectoryBusy(false);
    }
  }

  async function importHydraSource(entry: { name: string; url: string }) {
    setBusy(true);
    setError('');
    setNotice('');
    try {
      const response = await fetch(entry.url, { headers: { Accept: 'application/json' } });
      if (!response.ok) throw new Error(entry.name + ': HTTP ' + response.status + '.');
      addSource(entry.name, entry.url, await response.json());
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Não foi possível importar esta fonte. Verifique CORS.');
    } finally {
      setBusy(false);
    }
  }

  async function importLocalFile(event: React.ChangeEvent<HTMLInputElement>) {
    const file = event.currentTarget.files?.[0];
    event.currentTarget.value = '';
    if (!file) return;
    if (!file.name.toLowerCase().endsWith('.json')) {
      setError('Selecione um arquivo .json.');
      return;
    }
    if (file.size > 16 * 1024 * 1024) {
      setError('O arquivo JSON excede o limite de 16 MB.');
      return;
    }
    setBusy(true);
    setError('');
    setNotice('');
    try {
      const payload: unknown = JSON.parse(await file.text());
      const fallbackName = file.name.replace(/\\.json$/i, '') || 'Catálogo local';
      addSource(fallbackName, '', payload);
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Não foi possível ler o arquivo JSON.');
    } finally {
      setBusy(false);
    }
  }

  async function importUrl(event: React.FormEvent) {
    event.preventDefault();
    const url = safeHttpUrl(sourceUrl);
    if (!url) { setError('Informe um endereço HTTP ou HTTPS válido.'); return; }
    setBusy(true); setError(''); setNotice('');
    try {
      const response = await fetch(url, { headers: { Accept: 'application/json' } });
      if (!response.ok) throw new Error('Servidor respondeu HTTP ' + response.status + '.');
      addSource(sourceName, url, await response.json());
      setSourceUrl('');
      setSourceName('');
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Falha ao carregar o catálogo. O servidor precisa permitir CORS.');
    } finally { setBusy(false); }
  }
  async function refreshSource(source: CatalogSource) {
    if (!source.url) return;
    setBusy(true); setError(''); setNotice('');
    try {
      const response = await fetch(source.url, { headers: { Accept: 'application/json' }, cache: 'no-store' });
      if (!response.ok) throw new Error('HTTP ' + response.status + ' ao atualizar ' + source.name + '.');
      const parsed = extractGames(await response.json(), source.name);
      const updated = { ...source, name: parsed.name, games: parsed.games, loadedAt: new Date().toISOString() };
      persist(sources.map((item) => item.id === source.id ? updated : item));
      setNotice(parsed.games.length + ' jogos atualizados em ' + parsed.name + '.');
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Falha ao atualizar a fonte. Verifique CORS.');
    } finally { setBusy(false); }
  }
  async function refreshAll() {
    const remote = sources.filter((source) => source.url);
    if (!remote.length) { setError('Adicione uma URL de fonte Hydra primeiro.'); return; }
    setBusy(true); setError(''); setNotice('');
    try {
      const updated = await Promise.all(remote.map(async (source) => {
        const response = await fetch(source.url, { headers: { Accept: 'application/json' }, cache: 'no-store' });
        if (!response.ok) throw new Error(source.name + ': HTTP ' + response.status);
        const parsed = extractGames(await response.json(), source.name);
        return { ...source, name: parsed.name, games: parsed.games, loadedAt: new Date().toISOString() };
      }));
      const byId = new Map(updated.map((source) => [source.id, source]));
      persist(sources.map((source) => byId.get(source.id) || source));
      setNotice(updated.length + ' fontes atualizadas.');
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Falha ao atualizar as fontes.');
    } finally { setBusy(false); }
  }
  async function startDownload(game: JsonCatalogGame, url: string) {
    if (!directArchiveUrl(url)) { setError('Esta URI não é um link direto ZIP/ISO/IMG/BIN aceito pelo downloader atual.'); return; }
    setError('');
    setNotice('');
    setDownloadStatus({ phase: 'Enviando solicitação', done: 0, total: game.sizeBytes, error: '', message: '' });
    setDownloadGame(game.title);
    try {
      const response = await fetch('/api/download-url', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ url, game: game.title }),
      });
      if (!response.ok) throw new Error(await response.text() || 'O Xbox recusou o download (HTTP ' + response.status + ').');
      setNotice('Download de ' + game.title + ' iniciado no Xbox.');
    } catch (e) {
      setDownloadGame('');
      setDownloadStatus((old) => ({ ...old, phase: '', error: e instanceof Error ? e.message : 'Não foi possível iniciar o download.' }));
      setError(e instanceof Error ? e.message : 'Não foi possível iniciar o download. Abra o XPLAY OS no Xbox e tente novamente.');
    }
  }

  const pct = downloadStatus.total > 0 ? Math.min(100, Math.floor(downloadStatus.done * 100 / downloadStatus.total)) : 0;
  return (
    <main className="space-y-5 text-white">
      <section className="xplay-glass rounded-2xl border border-white/10 p-5 md:p-6">
        <div className="flex items-center gap-3 mb-2">
          <div className="rounded-xl bg-violet-500/15 p-3"><FileJson className="w-6 h-6 text-violet-300" /></div>
          <div><h1 className="text-xl font-bold">Fontes JSON / Hydra</h1><p className="text-xs text-[#b8a8d8]">Importe fontes Hydra e catálogos compatíveis.</p></div>
        </div>
        <div className="mt-5 rounded-xl border border-violet-400/20 bg-violet-500/5 p-4 space-y-3">
          <div className="flex flex-wrap items-center justify-between gap-3">
            <div><h2 className="font-semibold text-sm">Diretório oficial Hydra Library</h2><p className="text-xs text-[#b8a8d8]">Descubra fontes públicas e importe os catálogos JSON para sua biblioteca.</p></div>
            <button type="button" disabled={directoryBusy} onClick={() => void loadHydraDirectory()} className="inline-flex items-center gap-2 rounded-xl bg-violet-600 px-4 py-2.5 text-xs font-semibold hover:bg-violet-500 disabled:opacity-50"><RefreshCw size={15}/>{directoryBusy ? 'Consultando…' : directoryLoaded ? 'Atualizar diretório' : 'Buscar fontes Hydra'}</button>
          </div>
          {hydraDirectory.length > 0 && <div className="grid grid-cols-1 md:grid-cols-2 gap-2">
            {hydraDirectory.map((entry) => {
              const imported = sources.some((source) => source.url === entry.url);
              return <div key={entry.url} className="rounded-lg border border-white/10 bg-black/20 p-3 flex items-center justify-between gap-3">
                <div className="min-w-0"><div className="text-sm font-semibold truncate">{entry.name}</div><div className="text-[10px] text-[#b8a8d8] truncate">{entry.url}</div></div>
                <button type="button" disabled={busy || imported} onClick={() => void importHydraSource(entry)} className="shrink-0 rounded-lg border border-violet-300/30 px-3 py-2 text-[11px] font-semibold hover:bg-violet-500/15 disabled:opacity-40">{imported ? 'Importada' : 'Importar'}</button>
              </div>;
            })}
          </div>}
        </div>
        <form onSubmit={importUrl} className="grid grid-cols-1 md:grid-cols-[1fr_2fr_auto] gap-2 mt-5">
          <input value={sourceName} onChange={(e) => setSourceName(e.target.value)} placeholder="Nome da fonte (opcional)" aria-label="Nome da fonte" className="min-w-0 rounded-xl bg-black/40 border border-white/15 px-3 py-3 text-sm" />
          <input value={sourceUrl} onChange={(e) => setSourceUrl(e.target.value)} placeholder="URL direta do arquivo .json" aria-label="URL do catálogo JSON" className="min-w-0 rounded-xl bg-black/40 border border-white/15 px-3 py-3 text-sm" />
          <button disabled={busy} className="rounded-xl px-5 py-3 bg-violet-600 hover:bg-violet-500 disabled:opacity-50 font-semibold text-sm flex items-center justify-center gap-2"><Link2 size={16}/>{busy ? 'Importando…' : 'Adicionar fonte'}</button>
        </form>
        <div className="flex flex-wrap items-center gap-3 mt-3">
          <label className="inline-flex cursor-pointer items-center gap-2 rounded-xl border border-violet-300/30 bg-violet-500/10 px-4 py-2.5 text-sm font-semibold hover:bg-violet-500/20">
            <FileJson size={16}/> Importar arquivo JSON
            <input type="file" accept=".json,application/json" disabled={busy} onChange={(event) => void importLocalFile(event)} className="sr-only" />
          </label>
          <button type="button" disabled={busy || !sources.some((source) => source.url)} onClick={() => void refreshAll()} className="inline-flex items-center gap-2 rounded-xl border border-white/15 bg-white/5 px-4 py-2.5 text-sm hover:bg-white/10 disabled:opacity-40"><RefreshCw size={16}/>{busy ? 'Atualizando…' : 'Atualizar fontes URL'}</button>
          <span className="text-xs text-[#b8a8d8]">Hydra: name + downloads[] · Também aceita games[], catalog[] e items[]</span>
        </div>
        {error && <p role="alert" className="mt-4 flex gap-2 text-sm text-red-300"><AlertCircle size={17}/>{error}</p>}
        {notice && <p role="status" className="mt-4 flex gap-2 text-sm text-emerald-300"><CheckCircle2 size={17}/>{notice}</p>}
      </section>

      {(downloadGame || downloadStatus.error) && (
        <section className="xplay-glass rounded-xl border border-violet-400/30 p-4 space-y-2">
          <div className="flex justify-between gap-3 text-sm"><b>{downloadStatus.error ? 'Download falhou' : 'Download no Xbox: ' + downloadGame}</b><span>{downloadStatus.total ? pct + '%' : downloadStatus.phase}</span></div>
          <div className="h-2 rounded-full bg-black/40 overflow-hidden"><div className="h-full bg-violet-500 transition-all" style={{ width: pct + '%' }}/></div>
          <p className="text-xs text-[#b8a8d8]">{downloadStatus.error || (downloadStatus.total ? formatSize(downloadStatus.done) + ' / ' + formatSize(downloadStatus.total) : downloadStatus.phase || 'Aguardando status do Xbox…')}</p>
        </section>
      )}

      <section className="space-y-3">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <div><h2 className="text-lg font-bold">Catálogo importado</h2><p className="text-xs text-[#b8a8d8]">{sources.length} fontes · {allGames.length} jogos</p></div>
          <input value={filter} onChange={(e) => setFilter(e.target.value)} placeholder="Buscar jogo…" aria-label="Buscar jogos JSON" className="rounded-full bg-black/40 border border-white/15 px-4 py-2 text-sm" />
        </div>
        {sources.map((source) => (
          <div key={source.id} className="xplay-glass rounded-xl border border-white/10 px-4 py-3 flex items-center justify-between gap-3">
            <div className="min-w-0"><div className="font-semibold text-sm truncate">{source.name}</div><div className="text-xs text-[#b8a8d8] truncate">{source.url || 'Arquivo local'} · {source.games.length} jogos · {new Date(source.loadedAt).toLocaleString()}</div></div>
            <div className="flex items-center gap-1 shrink-0"><button type="button" disabled={busy || !source.url} onClick={() => void refreshSource(source)} className="p-2 rounded-lg hover:bg-violet-500/15 text-violet-200 disabled:opacity-40" aria-label={'Atualizar fonte ' + source.name}><RefreshCw size={17}/></button><button type="button" onClick={() => persist(sources.filter((item) => item.id !== source.id))} className="p-2 rounded-lg hover:bg-red-500/15 text-red-300" aria-label={'Remover fonte ' + source.name}><Trash2 size={17}/></button></div>
          </div>
        ))}
        {visibleGames.length === 0 ? <div className="rounded-xl border border-dashed border-white/15 p-8 text-center text-sm text-[#b8a8d8]">Nenhum jogo importado. Adicione uma URL de fonte Hydra.</div> : (
          <div className="grid grid-cols-1 sm:grid-cols-2 xl:grid-cols-3 gap-3">
            {visibleGames.map((game) => {
              const added = libraryIds.includes(game.id);
              return <article key={game.id + game.sourceName} className="xplay-glass rounded-xl overflow-hidden border border-white/10">
                {game.coverUrl ? <img src={game.coverUrl} alt="" loading="lazy" className="w-full aspect-video object-cover bg-black/30"/> : <div className="aspect-video bg-gradient-to-br from-[#24164b] to-[#0b1225] flex items-center justify-center"><FileJson className="w-10 h-10 text-violet-300/60"/></div>}
                <div className="p-4 space-y-2">
                  <h3 className="font-bold">{game.title}</h3>
                  <p className="text-xs text-[#b8a8d8] line-clamp-2">{game.description || 'Fonte: ' + game.sourceName}</p>
                  <div className="flex flex-wrap gap-2 text-[11px] text-[#c4b5fd]"><span>{game.architecture === 'unknown' ? 'Arquitetura não informada' : game.architecture.toUpperCase()}</span><span>· {formatSize(game.sizeBytes)}</span>{game.uploadDate && <span>· {game.uploadDate.slice(0, 10)}</span>}</div>
                  <div className="flex items-center gap-2 pt-1">
                    <button type="button" disabled={added} onClick={() => onAddToLibrary(game)} className="flex-1 rounded-lg bg-violet-600 hover:bg-violet-500 disabled:bg-white/10 disabled:text-white/50 px-3 py-2 text-xs font-semibold flex items-center justify-center gap-2"><Plus size={14}/>{added ? 'Na biblioteca' : 'Adicionar à biblioteca'}</button>
                    {game.downloadOptions?.length ? <div className="flex flex-wrap gap-1">{game.downloadOptions.map((url, index) => <button key={url} type="button" disabled={Boolean(downloadGame) || !directArchiveUrl(url)} onClick={() => void startDownload(game, url)} className="p-2 rounded-lg border border-white/15 hover:bg-white/10 disabled:opacity-35" aria-label={'Baixar opção ' + (index + 1) + ' de ' + game.title} title={directArchiveUrl(url) ? 'Baixar opção ' + (index + 1) + ' no Xbox' : 'URI externa/magnet não suportada pelo downloader atual'}><Download size={15}/><span className="ml-1 text-[10px]">{index + 1}</span></button>)}</div> : <span className="text-[10px] text-amber-200">Fonte sem URIs HTTP(S)</span>}
                  </div>
                </div>
              </article>;
            })}
          </div>
        )}
      </section>
      <p className="text-[11px] text-[#8f85aa]">O gerenciador aceita URLs públicas de fontes Hydra, permite atualizar e remover fontes e mostra cada URI anunciada. O downloader atual aceita apenas links HTTP(S) diretos para ZIP/ISO/IMG/BIN; magnet e páginas de hospedagem ainda não são suportados. Use apenas arquivos que você tem direito de baixar. A instalação só é confirmada após extração e verificação local; a execução ainda depende da compatibilidade com Tiramisu.</p>
    </main>
  );
}
