#!/usr/bin/env python3
"""Accessibility/i18n static gate: real QML scan."""
import re, sys
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
QML=ROOT/'cpp/shell/qmlui/qml'
files=list(QML.rglob('*.qml'))
text='\n'.join(p.read_text(encoding='utf-8',errors='replace') for p in files)
checks=[]
def chk(n,c,a): checks.append(c); print(('PASS' if c else 'FAIL'),'|',n,'|',a)
chk('qml files present', len(files)>0, f'files={len(files)}')
qs=len(re.findall(r'\bqsTr\s*\(',text))
chk('qsTr used for translatable strings', qs>=50, f'qsTr={qs}')
acc=len(re.findall(r'\bAccessible\.',text))
chk('Accessible.* present', acc>0, f'Accessible={acc}')
for comp in ('AppButton.qml','AppIconButton.qml','AppSearchField.qml'):
    p=QML/'components'/comp
    s=p.read_text(encoding='utf-8',errors='replace') if p.exists() else ''
    chk(f'{comp} declares Accessible.name', re.search(r'Accessible\.name',s) is not None, 'found' if 'Accessible.name' in s else 'missing')
ts=list((ROOT/'cpp/shell/qmlui').rglob('*.ts'))
chk('translation .ts files exist', len(ts)>0, f'ts={len(ts)}')
unfinished=0
for p in ts:
    unfinished += len(re.findall(r'type\s*=\s*["\']unfinished["\']', p.read_text(encoding='utf-8', errors='replace')))
chk('ts has no unfinished translations', unfinished==0, f'unfinished={unfinished}')

main_cpp=(ROOT/'cpp/shell/qmlui/main.cpp').read_text(encoding='utf-8', errors='replace')
chk('runtime language switch code present',
    'QTranslator' in main_cpp and 'retranslate' in main_cpp and 'layoutDirection' in main_cpp,
    'QTranslator/retranslate/layoutDirection')

settings_h=(ROOT/'cpp/shell/qmlui/core/vm_settings.h').read_text(encoding='utf-8', errors='replace')
settings_cpp=(ROOT/'cpp/shell/qmlui/core/vm_settings.cpp').read_text(encoding='utf-8', errors='replace')
chk('Settings language property/setter present',
    'Q_PROPERTY(QString language' in settings_h and 'setLanguage' in settings_h and 'setLanguage' in settings_cpp,
    'settings.language')

page_settings=(QML/'pages/PageSettings.qml').read_text(encoding='utf-8', errors='replace')
chk('PageSettings language selector present',
    'Settings.language' in page_settings and 'en_US' in page_settings and 'zh_CN' in page_settings,
    'PageSettings language selector')
print('SUMMARY:', 'PASS' if all(checks) else 'FAIL', f'checks={len(checks)}')
sys.exit(0 if all(checks) else 1)