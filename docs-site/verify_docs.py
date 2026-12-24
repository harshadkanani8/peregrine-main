# -*- coding: utf-8 -*-
"""
website/verify_docs.py
Verification script for Peregrine documentation website:
Validates doc IDs, search index, internal anchors, and responsive elements.
"""

import os
import re
import sys

WEBSITE_DIR = os.path.dirname(os.path.abspath(__file__))
INDEX_HTML = os.path.join(WEBSITE_DIR, "index.html")
SEARCH_INDEX_JS = os.path.join(WEBSITE_DIR, "js", "search_index.js")
CSS_FILE = os.path.join(WEBSITE_DIR, "css", "notate-theme.css")

errors = []

def check(condition, msg):
    if not condition:
        errors.append(msg)

with open(INDEX_HTML, "r", encoding="utf-8") as f:
    html = f.read()

with open(SEARCH_INDEX_JS, "r", encoding="utf-8") as f:
    search_js = f.read()

with open(CSS_FILE, "r", encoding="utf-8") as f:
    css = f.read()

# 1. Check doc-ids
doc_ids = re.findall(r'data-doc-id="([^"]+)"', html)
print(f"[*] Found {len(doc_ids)} doc sections.")
check(len(doc_ids) == 27, f"Expected 27 doc sections, got {len(doc_ids)}")

# 2. Check search index parity
search_ids = re.findall(r'id:\s*"([^"]+)"', search_js)
print(f"[*] Found {len(search_ids)} search entries.")
check(set(doc_ids) == set(search_ids), "Doc IDs and search IDs mismatch!")

# 3. Check internal hash anchors
all_hashes = set(re.findall(r'href="#([a-zA-Z0-9_\-]+)"', html))
element_ids = set(re.findall(r'\bid="([^"]+)"', html))
valid_targets = set(doc_ids) | element_ids | {"home", "quickstart", "download"}
for target in all_hashes:
    check(target in valid_targets, f"Broken internal anchor href='#{target}'")

# 4. Check responsive elements in HTML and CSS
check("sidebarBackdrop" in html, "Missing #sidebarBackdrop in HTML")
check(".sidebar-backdrop" in css, "Missing .sidebar-backdrop in CSS")
check("@media (max-width: 992px)" in css, "Missing 992px media query in CSS")
check("@media (max-width: 768px)" in css, "Missing 768px media query in CSS")
check("@media (max-width: 560px)" in css, "Missing 560px media query in CSS")
check("@media (max-width: 440px)" in css, "Missing 440px media query in CSS")
check("drawer-open" in css, "Missing body.drawer-open in CSS")

# 5. Check branding
check("Designed with clean modern aesthetics inspired by Notate" not in html,
      "Prohibited branding string detected in HTML!")
check("Designed with clean modern aesthetics inspired by Notate" not in css,
      "Prohibited branding string detected in CSS!")

if errors:
    print(f"FAILED ({len(errors)} errors):")
    for e in errors:
        print(" [X] " + e)
    sys.exit(1)
else:
    print("ALL 27 SECTIONS & RESPONSIVE RULES VERIFIED SUCCESSFULLY!")
    sys.exit(0)
