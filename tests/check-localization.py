#!/usr/bin/env python3
"""Check that device-facing Russian source strings have English catalogue entries."""
import json
import re
from collections import Counter
from pathlib import Path
from xml.etree import ElementTree as ET

root = Path(__file__).resolve().parents[1]
ctx = ET.parse(root / 'translations/kobrowse_en.ts').getroot()
messages = {}
compact = {'BrowserMenu', 'BrowserListing', 'ImageViewer', 'SearchWindow', 'TextEditor', 'KobrowseSettings'}
placeholder = re.compile(r'%(?:L?\d+|n)')
for context in ctx.findall('context'):
    name = context.findtext('name')
    for message in context.findall('message'):
        source = message.findtext('source')
        tr = message.find('translation')
        forms = [n.text for n in tr.findall('numerusform')] if message.get('numerus') else [tr.text]
        assert (name, source) not in messages, (name, source, 'duplicate')
        assert forms and all(forms) and tr.get('type') != 'unfinished', (name, source)
        for text in forms:
            assert Counter(placeholder.findall(source)) == Counter(placeholder.findall(text)), (source, text)
            if name in compact and len(source) <= 35 and not message.get('numerus'):
                assert len(text) <= max(len(source) + 4, len(source) * 1.35), (source, text, 'long label')
        messages[name, source] = forms

# Match quoted literals before comments so URLs inside strings are kept intact.
lex = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'')
marked = re.compile(r'(?:QCoreApplication::translate|QT_TRANSLATE_NOOP)\(\s*("[^"\n]+"),\s*("(?:[^"\\\n]|\\.)*")')
exempt = {
    'builtin_keyboard_layout.h': {'йцукенгшщзх', 'фывапролджэ', 'ячсмитьбю', 'ъ', 'ь', 'ё'},
    'kobrowse.cc': {'    run: (нет шрифта)\n', ' inFont(Д)=', ' wД=', ' | кир:', ' лат:',
                    '=== Гарнитуры (кириллица: + / -)\n',
                    '\n=== Видимые надписи с кириллицей: класс | объект | запрошенный шрифт | фактический | px | разрядка | регистр | текст\n',
                    'canSuspend не вызывался ни разу',
                    'canSuspend: вызовов %1, последний %2 мс назад (вызвал %3): %4 (дальше по цепочке %5, держателей %6)',
                    'Подстановки для Avenir: '},
}
for path in (root / 'src').rglob('*'):
    if path.suffix not in {'.h', '.cc'}:
        continue
    source = path.read_text()
    positions = {}
    for match in marked.finditer(source):
        key = (json.loads(match[1]), json.loads(match[2]))
        assert key in messages, (path.name, 'missing catalogue entry', key)
        positions[match.start(2)] = key
    for token in lex.finditer(source):
        raw = token[0]
        if not raw.startswith('"') or not re.search('[А-Яа-яЁё]', raw):
            continue
        text = json.loads(raw)
        assert token.start() in positions or text in exempt.get(path.name, ()), (path.name, 'unmarked literal', text)
print(f'Checked {len(messages)} translated messages')
