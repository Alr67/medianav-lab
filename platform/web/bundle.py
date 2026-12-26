# SPDX-License-Identifier: MIT
"""Bundle the dashboard and its licenses into one offline HTML file."""
from base64 import b64encode
from pathlib import Path
from string import Template

assets = Path(__file__).parent
out = Path("build/web")
page = Template((assets / "index.html").read_text(encoding="utf-8")).substitute(
    css=(assets / "lab.css").read_text(encoding="utf-8"),
    js=(assets / "lab.js").read_text(encoding="utf-8"),
    wasm=b64encode((out / "lab.wasm").read_bytes()).decode("ascii"),
    license=Path("LICENSE").read_text(encoding="utf-8"),
    font_license=Path("third_party/font/LICENSE").read_text(encoding="utf-8"),
)
(out / "index.html").write_text(page, encoding="utf-8")
