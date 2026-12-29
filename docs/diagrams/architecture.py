"""Architecture diagram, drawn with open-diagram (https://github.com/lukendeasy/open-diagram).
Regenerate: pip install open-diagram (Python >= 3.10); python3 docs/diagrams/architecture.py
Writes architecture.svg next to this script (no browser needed)."""
import os
from open_diagram import Diagram, Panel, Tiles, Theme

# Phone-friendly: narrow vertical layout, large text, opaque white background.
T = Theme(title=24, subtitle=16, panel_title=19, panel_sub=15, tile=17, tile_sub=15, body=15, small=15, legend=15, min_text=14)
def P(title, items, sub=None):
    return Panel(title, Tiles(items, cols=1), sub=sub)
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "architecture")

d = Diagram("xzg_ir_component", subtitle="One worker task, one command layer", theme=T, legend=False, routing="orthogonal")
(app,), (api, mqtt), (core,), (drv,), (led, rx) = d.rows([
    [P("Your application", ["Network, HTTP server", "MQTT client, settings"], sub="xzg_ir_start(cfg)")],
    [P("api/", ["REST /api/ir/*"]), P("mqtt/", ["Topics", "HA + HOMEd discovery"])],
    [P("core/", ["Commands, learning", "Codec, presets", "Virtual devices"])],
    [P("driver/", ["Worker task", "RMT send, receive"])],
    [P("IR LED", ["via transistor"]), P("IR receiver", ["module"])],
], col_gap=36, gap=52)
d.link(app, api); d.link(app, mqtt)
d.link(api, core); d.link(mqtt, core); d.link(core, drv)
d.link(drv, led); d.link(rx, drv, start="top", end="bottom")
d.save(OUT, png=False)
