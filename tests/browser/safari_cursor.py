"""Exercise native macOS Safari with the same WASM demo used by Chromium."""

from selenium import webdriver
from selenium.webdriver.common.actions.action_builder import ActionBuilder
from selenium.webdriver.common.by import By
from selenium.webdriver.common.keys import Keys
from selenium.webdriver.support.ui import WebDriverWait


with webdriver.Safari() as browser:
    print("Safari", browser.capabilities["browserVersion"], flush=True)
    browser.get("http://localhost:8123/ui_3d_demo/index.html")
    wait = WebDriverWait(browser, 15)
    wait.until(lambda d: d.execute_script("return typeof Module?.ntSetCursorMode === 'function'"))
    canvas = browser.find_element(By.ID, "canvas")
    browser.execute_script("""
        window.cursorEvents = [];
        for (const type of ['pointerlockchange', 'pointerlockerror', 'keydown', 'keyup'])
            document.addEventListener(type, e => cursorEvents.push([type, e.key, e.code, e.target.nodeName]), true);
    """)
    for _ in range(2):
        press = ActionBuilder(browser)
        press.pointer_action.move_to(canvas)
        press.pointer_action.pointer_down(button=2)
        press.perform()
        # Let the game request the lock from its own frame while the button is held.
        browser.execute_async_script("const done = arguments[0]; requestAnimationFrame(() => requestAnimationFrame(done))")
        release = ActionBuilder(browser)
        release.pointer_action.pointer_up(button=2)
        release.perform()
        wait.until(lambda d: d.execute_script("return document.pointerLockElement === arguments[0]", canvas))
        print("Pointer locked", flush=True)
        escape = ActionBuilder(browser)
        escape.key_action.key_down(Keys.ESCAPE)
        escape.key_action.key_up(Keys.ESCAPE)
        escape.perform()
        try:
            wait.until(lambda d: d.execute_script("return !document.pointerLockElement"))
        finally:
            print(browser.execute_script("return cursorEvents.splice(0)"), flush=True)
        print("Escape released the pointer", flush=True)
