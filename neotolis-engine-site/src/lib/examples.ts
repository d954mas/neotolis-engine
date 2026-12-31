import fs from 'node:fs';
import { getCollection } from 'astro:content';

interface Size {
  raw: number;
  gzip: number;
}

export interface SizeEntry {
  engine: Size;
  resources: Size;
  total: Size;
  files: Record<string, Size>;
}

// Shown in this order, one topic per line. A new example goes to the end of its topic;
// one missing here goes last.
const ORDER = [
  ...['asteroids', 'sponza', 'skeletal_showcase'], // scenes
  ...['ui_showcase', 'ui_3d_demo', 'text', 'slice9_demo'], // UI and text
  ...['bunnymark', 'bench_shapes'], // stress tests
  ...['aa_showcase', 'rtt_showcase', 'atlas', 'textured_quad', 'spinning_cube'], // rendering
  ...['gamepad_showcase'], // input
  ...['hello'], // the minimum
];

const rank = (id: string) => (ORDER.includes(id) ? ORDER.indexOf(id) : ORDER.length);

const covers = import.meta.glob<string>('../../../examples/*/site_promo/cover.webp', {
  eager: true, query: '?url', import: 'default',
});
const previews = import.meta.glob<string>('../../../examples/*/site_promo/preview.mp4', {
  eager: true, query: '?url', import: 'default',
});

// CI checks the size history out next to the site; a local build reads the published copy.
async function latestSize(id: string): Promise<SizeEntry | undefined> {
  const local = `../gh-pages-data/sizes/${id}.json`;
  try {
    const history = fs.existsSync(local)
      ? JSON.parse(fs.readFileSync(local, 'utf-8'))
      : await (await fetch(`https://d954mas.github.io/neotolis-engine/sizes/${id}.json`)).json();
    return history.at(-1);
  } catch {
    return undefined;
  }
}

export async function getExamples() {
  const entries = await getCollection('examples');
  entries.sort((a, b) => rank(a.id) - rank(b.id) || a.id.localeCompare(b.id));
  return Promise.all(
    entries.map(async (entry) => ({
      id: entry.id,
      ...entry.data,
      cover: covers[`../../../examples/${entry.id}/site_promo/cover.webp`],
      preview: previews[`../../../examples/${entry.id}/site_promo/preview.mp4`],
      size: await latestSize(entry.id),
      hasCredits: fs.existsSync(`../examples/${entry.id}/CREDITS.md`),
    })),
  );
}

export type Example = Awaited<ReturnType<typeof getExamples>>[number];

export function formatSize(bytes: number): string {
  if (bytes >= 1048576) return `${(bytes / 1048576).toFixed(1)} MB`;
  if (bytes >= 1024) return `${Math.round(bytes / 1024)} KB`;
  return `${bytes} B`;
}
