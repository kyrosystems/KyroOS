#!/usr/bin/env python3
"""Generate a local GitHub Wiki tree without altering a remote repository."""
import re
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/wiki'
WIKI = 'https://github.com/kyrosystems/KyroOS/wiki/'
RAW = 'https://raw.githubusercontent.com/kyrosystems/KyroOS/dev/'
SOURCE = 'https://github.com/kyrosystems/KyroOS/blob/dev/'
LINK = re.compile(r'(\]\()([^ )]+)(\))')


def pages():
    result = {ROOT / 'wiki/Home.md': 'Home', ROOT / 'README.md': 'Project',
              ROOT / 'abi/syscalls.md': 'ABI', ROOT / 'abi/posix_matrix.md': 'POSIX'}
    result.update({ROOT/'TODO.md':'TODO',ROOT/'THIRD_PARTY.md':'Notices',
                   ROOT/'wiki/_Sidebar.md':'_Sidebar',ROOT/'wiki/_Footer.md':'_Footer'})
    for lang in ('en', 'ru'):
        for p in sorted((ROOT / ('docs_' + lang)).glob('*.md')):
            name = 'Handbook' if p.stem == 'README' else p.stem.replace('_', '-')
            result[p] = lang.upper() + '-' + name
    return result


def render(p, names):
    def link(m):
        url = m[2]
        if url.startswith(('https://', 'http://', 'mailto:', '#')):
            return m[0]
        path, sep, fragment = url.partition('#')
        dest = (p.parent / path).resolve()
        relative = dest.relative_to(ROOT)
        if not dest.exists():
            raise ValueError(f'Broken link in {p.name}: {url}')
        if dest in names:
            target = WIKI + names[dest]
        else:
            base = RAW if dest.suffix == '.png' else SOURCE
            target = base + quote(relative.as_posix())
        return m[1] + target + sep + fragment + m[3]
    text = LINK.sub(link, p.read_text(encoding='utf-8'))
    if p.parent.name in ('docs_ru','docs_en'):
        other = 'en' if p.parent.name == 'docs_ru' else 'ru'
        translated = ROOT / ('docs_'+other) / p.name
        nav = f'[Home]({WIKI}Home)'
        if translated in names:
            language = 'English' if other == 'en' else 'Русский'
            nav += f' · [{language}]({WIKI}{names[translated]})'
        nav += f' · [Source]({SOURCE}{p.relative_to(ROOT).as_posix()})'
        text = nav + '\n\n' + text
    return text


def main():
    names = pages()
    data = {name: render(p, names) for p, name in names.items()}
    if len(data) != len(names):
        raise ValueError('Duplicate wiki page name')
    OUT.mkdir(parents=True, exist_ok=True)
    for name, text in data.items():
        (OUT / (name + '.md')).write_text(text, encoding='utf-8')
    print(f'Validated local links and exported {len(data)} wiki pages to {OUT}')


if __name__ == '__main__':
    main()
