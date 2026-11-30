"""Exercise native macOS Safari with the same WASM demo used by Chromium."""

from selenium import webdriver
from selenium.webdriver.common.actions.action_builder import ActionBuilder
from selenium.webdriver.common.by import By
from selenium.webdriver.support.ui import WebDriverWait


with webdriver.Safari() as browser:
    print("Safari", browser.capabilities["browserVersion"], flush=True)
    browser.get("http://localhost:8123/ui_3d_demo/index.html")
    wait = WebDriverWait(browser, 15)
    wait.until(lambda d: d.execute_script("return typeof Module?.ntSetCursorMode === 'function'"))
    canvas = browser.find_element(By.ID, "canvas")
    for _ in range(2):
        # A short click ends before the game's frame asks for the lock: the click's activation must grant it.
        click = ActionBuilder(browser)
        click.pointer_action.move_to(canvas)
        click.pointer_action.pointer_down(button=2)
        click.pointer_action.pointer_up(button=2)
        click.perform()
        wait.until(lambda d: d.execute_script("return document.pointerLockElement === arguments[0]", canvas))
        print("Pointer locked", flush=True)
        # The host ends the lock, as Safari does on Escape; the mode ends and the next click asks again.
        browser.execute_script("document.exitPointerLock()")
        wait.until(lambda d: d.execute_script("return !document.pointerLockElement"))
        print("Host exit released the pointer", flush=True)
