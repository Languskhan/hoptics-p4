#!/usr/bin/env python3
"""Gzip the dashboard's files for the firmware (run by main/CMakeLists.txt): WEB_INDEX, WEB_CSS and WEB_JS from
web_assets.h and web/reach.js. Usage: gz_web.py <main dir> <out dir>"""
import gzip, os, re, sys
main, out = sys.argv[1], sys.argv[2]
src = open(os.path.join(main, 'web_assets.h'), encoding='utf-8').read()
def asset(name): return re.search(r'char %s\[\] = R"HX\((.*?)\)HX";' % name, src, re.S).group(1).encode()
files = {'index.html': asset('WEB_INDEX'), 'app.css': asset('WEB_CSS'), 'app.js': asset('WEB_JS'),
         'reach.js': open(os.path.join(main, 'web', 'reach.js'), 'rb').read()}
for name, data in files.items():
    with open(os.path.join(out, name + '.gz'), 'wb') as f: f.write(gzip.compress(data, 9, mtime=0))
