#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the browser smoke test against the built dashboard and save screenshots."""
import argparse
from pathlib import Path
from tempfile import TemporaryDirectory

from playwright.sync_api import expect, sync_playwright


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("site", type=Path)
    parser.add_argument("screenshots", type=Path)
    parser.add_argument("--browser", help="Path to a local Chromium or Chrome executable")
    args = parser.parse_args()
    args.screenshots.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(dir=args.site.resolve().parent) as tmp:
        page = Path(tmp) / "standalone.html"
        page.write_bytes(args.site.read_bytes())
        check(page.as_uri(), args)


def check(url, args):
    with sync_playwright() as playwright:
        with playwright.chromium.launch(executable_path=args.browser) as browser:
            page = browser.new_page(viewport={"width": 800, "height": 480}, device_scale_factor=1)
            errors = []
            page.on("pageerror", errors.append)
            page.context.set_offline(True)
            page.goto(url)
            expect(page.locator("html")).to_have_attribute("lang", "fr")

            def button(name):
                return page.get_by_role("button", name=name, exact=True)

            expect(button("Accueil")).to_have_attribute("aria-current", "page")
            page.screenshot(path=args.screenshots / "home.png")

            page.keyboard.press("Tab")
            expect(button("Voir la radio")).to_be_focused()
            page.keyboard.press("Tab")
            expect(button("Position GPS")).to_be_focused()
            page.keyboard.press("Enter")
            expect(button("Retour")).to_be_focused()
            expect(page.get_by_role("status")).to_contain_text("GPS simulé. Latitude 48,8584 nord")
            page.screenshot(path=args.screenshots / "gps.png")
            page.keyboard.press("Enter")
            expect(button("Voir la radio")).to_be_focused()
            page.keyboard.press("Enter")
            expect(button("Aurore FM 88,4")).to_be_focused()
            expect(page.get_by_role("status")).to_contain_text("Aurore FM 88,4. Le réveil en direct")
            page.keyboard.press("Tab")
            expect(button("FM 94,7")).to_be_focused()
            page.keyboard.press("Space")
            expect(button("FM 94,7")).to_have_attribute("aria-pressed", "true")
            expect(page.get_by_role("status")).to_contain_text("FM 94,7. Sans RDS")
            expect(page.get_by_role("status")).not_to_contain_text("Aurore")
            expect(button("Aurore FM 88,4")).to_have_attribute("aria-pressed", "false")
            for name in ("Rivage FM 103,2", "Baisser le volume de démo", "Augmenter le volume de démo",
                         "Accueil", "Radio", "Médias"):
                page.keyboard.press("Tab")
                expect(button(name)).to_be_focused()
            page.keyboard.press("Enter")
            expect(button("Lire la démo")).to_be_focused()
            button("Radio").click()
            button("Rivage FM 103,2").click()
            expect(button("Rivage FM 103,2")).to_have_attribute("aria-pressed", "true")
            page.screenshot(path=args.screenshots / "radio.png")
            expect(page.get_by_role("status")).to_contain_text("Rivage FM 103,2. Le journal de la région")

            button("Médias").click()
            button("Lire la démo").click()
            expect(button("Pause démo")).to_be_visible()
            page.screenshot(path=args.screenshots / "media.png")
            button("Augmenter le volume de démo").click()
            expect(page.get_by_role("status")).to_have_text("Écran Médias. Volume de démo 7 sur 10.")
            button("Baisser le volume de démo").click()
            expect(page.get_by_role("status")).to_have_text("Écran Médias. Volume de démo 6 sur 10.")

            button("Affichage").click()
            button("Jour").click()
            expect(button("Jour")).to_have_attribute("aria-pressed", "true")
            page.screenshot(path=args.screenshots / "day.png")
            button("Accueil").click()
            button("Voir la radio").click()
            expect(button("Rivage FM 103,2")).to_have_attribute("aria-pressed", "true")
            button("Affichage").focus()
            page.keyboard.press("Tab")
            expect(button("Quitter")).to_be_focused()
            page.keyboard.press("Enter")
            expect(button("Relancer la démo")).to_be_focused()
            expect(button("Radio")).to_be_hidden()
            page.keyboard.press("Enter")
            expect(button("Voir la radio")).to_be_focused()
            button("Radio").click()
            expect(button("Aurore FM 88,4")).to_have_attribute("aria-pressed", "true")
            button("Quitter").click()
            expect(button("Relancer la démo")).to_be_focused()
            assert not errors, errors

            touch = browser.new_page(viewport={"width": 390, "height": 844}, has_touch=True)
            touch.context.set_offline(True)
            touch.goto(url)
            touch.get_by_role("button", name="Position GPS").tap()
            expect(touch.get_by_role("status")).to_contain_text("8 satellites")
            touch.get_by_role("button", name="Retour").tap()
            touch.get_by_role("button", name="Voir la radio").tap()
            touch.get_by_role("button", name="FM 94,7", exact=True).tap()
            expect(touch.get_by_role("button", name="FM 94,7", exact=True)).to_have_attribute(
                "aria-pressed", "true"
            )


if __name__ == "__main__":
    main()
