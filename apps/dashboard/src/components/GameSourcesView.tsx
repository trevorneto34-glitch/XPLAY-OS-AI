import React, { useMemo, useState } from 'react';
import { Plus, RefreshCw, Save, Trash2, ExternalLink } from 'lucide-react';

type Source = { id: string; name: string; type: 'json' | 'folder' | 'store'; enabled: boolean; url: string; description: string };
const DEFAULT_SOURCES: Source[] = [
  { id: 'steam', name: 'Steam', type: 'store', enabled: true, url: '', description: 'Biblioteca Steam local — integração de runtime pendente' },
  { id: 'epic', name: 'Epic Games', type: 'store', enabled: true, url: '', description: 'Biblioteca Epic local — integração de runtime pendente' },
  { id: 'gog', name: 'GOG', type: 'store', enabled: true, url: '', description: 'Jogos instalados pelo GOG — integração de runtime pendente' },
  { id: 'custom-json', name: 'Fonte JSON personalizada', type: 'json', enabled: false, url: '', description: 'Catálogo remoto ou local em formato JSON' },
  { id: 'games-folder', name: 'Pasta de jogos', type: 'folder', enabled: true, url: 'D:\\\\Games', description: 'Pasta de jogos no armazenamento do console' },
];
const KEY = 'xplay-os-game-sources-v1';

export function GameSourcesView() {
  const [sources, setSources] = useState<Source[]>(() => {
    try { const saved = localStorage.getItem(KEY); return saved ? JSON.parse(saved) as Source[] : DEFAULT_SOURCES; }
    catch { return DEFAULT_SOURCES; }
  });
  const [jsonText, setJsonText] = useState(() => JSON.stringify({ version: 1, sources: DEFAULT_SOURCES }, null, 2));
  const [message, setMessage] = useState('As preferências desta prévia ficam salvas neste navegador.');
  const [showEditor, setShowEditor] = useState(false);
  const [syncing, setSyncing] = useState(false);
  const [loadingCatalog, setLoadingCatalog] = useState(false);
  const [catalogGames, setCatalogGames] = useState<Array<{ name: string; version?: string; description?: string; image?: string; downloadUrl?: string; pageUrl?: string; sourceName: string }>>([]);
  const jsonError = useMemo(() => { try { const v = JSON.parse(jsonText); if (!v || !Array.isArray(v.sources)) return 'O JSON precisa conter uma lista "sources".'; return ''; } catch (e) { return e instanceof Error ? e.message : 'JSON inválido'; } }, [jsonText]);

  const persist = (next: Source[]) => { setSources(next); try { localStorage.setItem(KEY, JSON.stringify(next)); setMessage('Fontes salvas nesta prévia.'); } catch { setMessage('Não foi possível salvar neste navegador.'); } };
  const toggle = (id: string) => persist(sources.map(s => s.id === id ? { ...s, enabled: !s.enabled } : s));
  const updateUrl = (id: string, url: string) => setSources(current => {
    const next = current.map(s => s.id === id ? { ...s, url } : s);
    try { localStorage.setItem(KEY, JSON.stringify(next)); } catch { /* keep the in-memory edit */ }
    return next;
  });
  const addJson = () => { const id = 'json-' + Date.now(); persist([...sources, { id, name: 'Nova fonte JSON', type: 'json', enabled: false, url: '', description: 'Fonte adicionada pelo usuário' }]); };
  const syncToConsole = async () => {
    if (jsonError) { setMessage(jsonError); return; }
    setSyncing(true);
    try {
      const parsed = JSON.parse(jsonText) as { version?: number; sources: Source[] };
      if (!parsed.sources.every(s => s && typeof s.id === 'string' && typeof s.name === 'string' && ['json','folder','store'].includes(s.type) && typeof s.enabled === 'boolean' && typeof s.url === 'string')) {
        setMessage('Estrutura inválida: cada fonte precisa de id, name, type, enabled e url.');
        return;
      }
      const response = await fetch('/api/game-sources', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ version: parsed.version ?? 1, sources: parsed.sources }),
      });
      if (!response.ok) throw new Error(await response.text() || ('HTTP ' + response.status));
      persist(parsed.sources);
      setMessage('Configuração enviada ao Xbox e biblioteca atualizada. Apenas fontes folder com caminho local são lidas pelo scanner nativo.');
    } catch (error) {
      setMessage('Não foi possível enviar ao Xbox: ' + (error instanceof Error ? error.message : 'falha de conexão'));
    } finally {
      setSyncing(false);
    }
  };

  const loadCatalogs = async () => {
    const remote = sources.filter(s => s.enabled && s.type === 'json' && s.url.startsWith('https://'));
    if (!remote.length) { setMessage('Adicione e ative uma fonte JSON com URL https://.'); return; }
    setLoadingCatalog(true);
    const found: Array<{ name: string; version?: string; description?: string; image?: string; downloadUrl?: string; pageUrl?: string; sourceName: string }> = [];
    const errors: string[] = [];
    try {
      for (const source of remote) {
        try {
          const response = await fetch('/api/catalog', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
            body: JSON.stringify({ url: source.url }),
          });
          if (!response.ok) throw new Error(await response.text() || ('HTTP ' + response.status));
          const data = await response.json() as { games?: Array<{ name: string; version?: string; description?: string; image?: string; downloadUrl?: string; pageUrl?: string }> };
          if (!Array.isArray(data.games)) throw new Error('JSON precisa conter a lista games');
          for (const game of data.games) if (game && typeof game.name === 'string' && game.name.trim()) found.push({ ...game, sourceName: source.name });
        } catch (error) { errors.push(source.name + ': ' + (error instanceof Error ? error.message : 'falha')); }
      }
      setCatalogGames(found);
      setMessage(errors.length ? 'Catálogo carregado com avisos: ' + errors.join(' | ') : found.length + ' jogo(s) encontrado(s) pelo Xbox.');
    } finally { setLoadingCatalog(false); }
  };

  const installGame = async (game: { name: string; downloadUrl?: string }) => {
    if (!game.downloadUrl) { setMessage('Esta entrada não possui downloadUrl.'); return; }
    try {
      const response = await fetch('/api/download-url', {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ url: game.downloadUrl, game: game.name }),
      });
      if (!response.ok && response.status !== 202) throw new Error(await response.text() || ('HTTP ' + response.status));
      setMessage('Download enviado ao Xbox: ' + game.name + '. A extração e a instalação serão feitas pelo Tiramisu.');
    } catch (error) {
      setMessage('Não foi possível iniciar o download: ' + (error instanceof Error ? error.message : 'falha'));
    }
  };
  const launchGame = async (game: { name: string }) => {
    try {
      const response = await fetch('/api/launch/' + encodeURIComponent(game.name), { method: 'POST' });
      if (!response.ok && response.status !== 202) throw new Error(await response.text() || ('HTTP ' + response.status));
      setMessage('Solicitação de abertura enviada ao Tiramisu: ' + game.name);
    } catch (error) {
      setMessage('Não foi possível abrir o jogo: ' + (error instanceof Error ? error.message : 'falha'));
    }
  };

  const importJson = () => {
    if (jsonError) { setMessage(jsonError); return; }
    const parsed = JSON.parse(jsonText) as { sources: Source[] };
    if (!parsed.sources.every(s => s && typeof s.id === 'string' && typeof s.name === 'string' && ['json','folder','store'].includes(s.type) && typeof s.enabled === 'boolean' && typeof s.url === 'string')) { setMessage('Estrutura inválida: cada fonte precisa de id, name, type, enabled e url.'); return; }
    persist(parsed.sources); setShowEditor(false);
  };

  return <section className="space-y-5">
    <div className="flex flex-wrap items-end justify-between gap-3">
      <div><p className="text-xs font-mono uppercase tracking-widest text-violet-300">XPLAY OS · GAME SOURCES</p><h1 className="text-3xl font-semibold mt-1">Fontes de jogos</h1><p className="text-sm text-white/60 mt-2">Organize catálogos e caminhos de jogos em um só lugar.</p></div>
      <div className="flex flex-wrap gap-2"><button className="control control--icon" onClick={() => setShowEditor(v => !v)}><span>JSON</span></button><button className="control control--primary" onClick={addJson}><Plus size={16}/> Adicionar fonte</button><button className="control" onClick={loadCatalogs} disabled={loadingCatalog}><RefreshCw size={15}/> {loadingCatalog ? "Buscando…" : "Buscar jogos"}</button></div>
    </div>
    <div className="rounded-xl border border-white/10 bg-white/[0.03] p-4 text-sm text-amber-200">A sincronização envia este JSON ao Xbox. Fontes JSON podem publicar catálogos remotos; o site precisa permitir CORS. O scanner nativo lê pastas locais; Steam/Epic/GOG ainda não estão conectados ao runtime.</div>
    {catalogGames.length > 0 && <div className="space-y-3"><h2 className="text-lg font-semibold">Catálogo das fontes</h2><div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-3">{catalogGames.map((game, index) => <article key={game.name + "-" + index} className="overflow-hidden rounded-xl border border-white/10 bg-white/[0.04]">{game.image && <img src={game.image} alt="" className="h-36 w-full object-cover" loading="lazy"/>}<div className="space-y-2 p-3"><h3 className="font-semibold">{game.name}</h3><p className="text-xs text-white/50">{game.sourceName}{game.version ? " · " + game.version : ""}</p>{game.description && <p className="text-sm text-white/60">{game.description}</p>}<div className="flex flex-wrap gap-3 text-sm">{game.pageUrl && <a className="text-violet-300 underline" href={game.pageUrl} target="_blank" rel="noreferrer">Página do jogo</a>}{game.downloadUrl && <button className="control control--primary" onClick={() => installGame(game)}>Baixar e instalar</button>}<button className="control" onClick={() => launchGame(game)}>Abrir no Tiramisu (após instalar)</button></div></div></article>)}</div></div>}
    <div className="grid gap-3 md:grid-cols-2">
      {sources.map(source => <article key={source.id} className="rounded-xl border border-white/10 bg-white/[0.035] p-4 space-y-3">
        <div className="flex items-center justify-between gap-3"><div><h2 className="font-semibold">{source.name}</h2><p className="text-xs text-white/50">{source.type.toUpperCase()} · {source.id}</p></div><button onClick={() => toggle(source.id)} className={`px-3 py-1.5 rounded-lg text-xs font-semibold ${source.enabled ? 'bg-violet-500 text-white' : 'bg-white/10 text-white/60'}`}>{source.enabled ? 'Ativada' : 'Desativada'}</button></div>
        <p className="text-sm text-white/60">{source.description}</p>
        <label className="block text-xs text-white/50">URL ou caminho da fonte<input value={source.url} onChange={e => updateUrl(source.id, e.target.value)} placeholder="https://exemplo.com/catalog.json" className="mt-1 w-full rounded-lg border border-white/10 bg-black/20 px-3 py-2 text-sm text-white"/></label>
      </article>)}
    </div>
    {showEditor && <div className="rounded-xl border border-white/10 bg-black/20 p-4 space-y-3"><div className="flex items-center justify-between"><h2 className="font-semibold">Importar / exportar configuração JSON</h2><button className="text-xs text-white/60" onClick={() => setJsonText(JSON.stringify({version:1,sources},null,2))}><RefreshCw size={14} className="inline mr-1"/>Atualizar editor</button></div><textarea value={jsonText} onChange={e => setJsonText(e.target.value)} rows={12} spellCheck={false} className="w-full rounded-lg border border-white/10 bg-[#080612] p-3 font-mono text-xs text-white"/><p className={jsonError ? 'text-xs text-red-300' : 'text-xs text-white/50'}>{jsonError || 'JSON válido. Importar substitui a lista atual.'}</p><button disabled={!!jsonError} onClick={importJson} className="control control--primary disabled:opacity-40"><Save size={15}/> Importar e salvar</button><button disabled={!!jsonError || syncing} onClick={syncToConsole} className="control control--primary disabled:opacity-40"><RefreshCw size={15}/> {syncing ? 'Enviando…' : 'Enviar para Xbox'}</button></div>}
    <p className="text-xs text-white/40">{message}</p>
  </section>;
}
