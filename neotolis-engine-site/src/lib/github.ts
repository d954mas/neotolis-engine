export const REPO_URL = 'https://github.com/d954mas/neotolis-engine';

// Counted at build time: every push to master redeploys the site.
async function countStars(): Promise<number | undefined> {
  const token = process.env.GITHUB_TOKEN;
  try {
    const res = await fetch('https://api.github.com/repos/d954mas/neotolis-engine', {
      headers: token ? { Authorization: `Bearer ${token}` } : {},
    });
    return res.ok ? (await res.json()).stargazers_count : undefined;
  } catch {
    return undefined;
  }
}

export const stars = await countStars();
