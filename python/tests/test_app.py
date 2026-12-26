import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

AppTest = pytest.importorskip("streamlit.testing.v1").AppTest
APP = os.path.join(os.path.dirname(__file__), "..", "app", "streamlit_app.py")


def run_app(fast=None):
    app = AppTest.from_file(APP, default_timeout=60).run()
    if fast is not None:
        next(n for n in app.number_input if n.label == "Fast window").set_value(fast)
    app.button[0].click().run()
    assert not app.exception
    return app


def test_default_backtest_renders_metrics():
    assert len(run_app().metric) == 4


def test_inverted_windows_show_an_error():
    assert "smaller than slow" in run_app(fast=50).error[0].value
