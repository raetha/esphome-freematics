"""The packages: what's copied between them stays the same in each."""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CARD_PACKAGES = ("sd-logs.yaml", "sd-tracking-server.yaml", "sd-ha-webhook.yaml")


def card_block(name: str) -> str:
    """The spi: and sd_card: blocks of a package, as written."""
    text = (ROOT / "packages" / name).read_text(encoding="utf-8")
    start = text.index("spi:\n")
    end = text.index("\n\n", text.index("sd_card:\n"))
    return text[start:end]


def test_every_card_package_has_the_same_card() -> None:
    blocks = {name: card_block(name) for name in CARD_PACKAGES}
    assert len(set(blocks.values())) == 1, blocks
    # Its pins come from the board package
    board = (ROOT / "packages" / "freematics-oneplus-b.yaml").read_text(
        encoding="utf-8"
    )
    for pin in ("sd_clk_pin", "sd_mosi_pin", "sd_miso_pin", "sd_cs_pin"):
        assert f"${{{pin}}}" in blocks[CARD_PACKAGES[0]]
        assert f"  {pin}: GPIO" in board


def test_no_package_adds_filters_to_another_ones_sensor() -> None:
    """ESPHome joins the lists of an extended sensor: filters given again run
    twice (the native API configuration's battery voltage was 11 times too
    high), and whatever else reads the sensor gets them too."""
    for path in sorted((ROOT / "packages").rglob("*.yaml")):
        for item in re.split(r"\n(?=  - )", path.read_text(encoding="utf-8")):
            if "id: !extend" in item.splitlines()[0]:
                assert "\n    filters:" not in item, f"{path.name}: {item}"
