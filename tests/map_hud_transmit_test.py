"""Protect map HUD transmission and registration of private KZ layouts."""
from pathlib import Path
import re

SRC = Path(__file__).resolve().parents[1] / "src"


def body(path, signature):
    source = (SRC / path).read_text()
    start = source.index(signature)
    return source[start:source.index("\n}", start)]


quiet = body("kz/quiet/kz_quiet.cpp", "void KZ::quiet::OnCheckTransmit(")
layout_filter = quiet[quiet.index("EntityInstanceByClassIter_t iterLayout"):]
assert re.search(
    r"if \(!KZ::hud::IsPrivateLayout\(handle\) \|\| targetPlayer->hudService->OwnsLayoutEntity\(handle\)\)"
    r"\s*\{\s*continue;\s*\}\s*pTransmitInfo->m_pTransmitEdict->Clear",
    layout_filter,
), "Map HUD must pass the filter while private layouts remain owner-only."

create = body("kz/hud/layout/entity.cpp", "CCSCustomHudLayout *KZ::hud::CreatePrivateLayout(")
assert "privateLayouts.insert(layout->GetRefEHandle().ToInt())" in create
assert "privateLayouts.find(handle.ToInt()) != privateLayouts.end()" in body(
    "kz/hud/layout/entity.cpp", "bool KZ::hud::IsPrivateLayout("
)
assert "privateLayouts.erase(handle.ToInt())" in body(
    "kz/hud/layout/entity.cpp", "void KZ::hud::ForgetPrivateLayout("
)
assert "KZ::hud::ForgetPrivateLayout(entity->GetRefEHandle())" in body(
    "utils/hooks.cpp", "void EntListener::OnEntityDeleted("
)

layout_dir = SRC / "kz/hud/layout"
for filename in ("entity.cpp", "gsmenu.cpp", "menu.cpp", "quickmenu.cpp", "rpmenu.cpp"):
    assert "KZ::hud::CreatePrivateLayout()" in (layout_dir / filename).read_text(), filename
raw_factory = 'CreateEntityByName<CCSCustomHudLayout>("custom_hud_layout")'
assert sum(path.read_text().count(raw_factory) for path in SRC.rglob("*.cpp")) == 1
assert raw_factory in create
print("Map HUD and private layout transmission regression checks passed")
