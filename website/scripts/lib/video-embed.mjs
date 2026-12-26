/** A YouTube or Vimeo page URL as an embeddable player URL, or null. */
export function videoEmbed(href) {
  let url;
  try {
    url = new URL(href);
  } catch {
    return null;
  }
  const host = url.hostname.replace(/^(www\.|m\.)/, '');
  let id;
  if (host === 'youtu.be') id = url.pathname.slice(1);
  else if (host === 'youtube.com' || host === 'youtube-nocookie.com') {
    if (url.pathname === '/watch') id = url.searchParams.get('v');
    else id = /^\/(?:embed|shorts|live)\/([\w-]+)/.exec(url.pathname)?.[1];
  }
  if (id && /^[\w-]{6,}$/.test(id)) {
    const start = Number.parseInt(
      url.searchParams.get('t') || url.searchParams.get('start') || '',
      10,
    );
    return {
      provider: 'YouTube',
      src: `https://www.youtube-nocookie.com/embed/${id}${start > 0 ? `?start=${start}` : ''}`,
    };
  }
  if (host === 'vimeo.com' || host === 'player.vimeo.com') {
    const vimeo = /(\d{6,})/.exec(url.pathname)?.[1];
    if (vimeo) return { provider: 'Vimeo', src: `https://player.vimeo.com/video/${vimeo}?dnt=1` };
  }
  return null;
}
