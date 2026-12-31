"""Tests for flexnet-registry. Run: REGISTRY_DB=... pytest -q registry/"""

import importlib
import json
import os
import sys

import pytest
from fastapi.testclient import TestClient

GOOD = {
    "callsign": "NODEA-4", "alias": "NODEA", "flexnet_version": "2.14.0",
    "linbpq_version": "6.0.26.8", "os": "linux",
    "links": {"axudp": 3, "kiss": 2}, "roles": ["transit", "crossport"],
    "destinations": 142, "locator": "JN45aa", "info": "Sysop <b>Op</b>",
}


@pytest.fixture()
def reg(tmp_path, monkeypatch):
    monkeypatch.setenv("REGISTRY_DB", str(tmp_path / "r.db"))
    (tmp_path / "latest.txt").write_text("2.15.0\n")
    monkeypatch.setenv("REGISTRY_LATEST_FILE", str(tmp_path / "latest.txt"))
    sys.path.insert(0, os.path.dirname(__file__))
    import app as appmod
    appmod = importlib.reload(appmod)
    return appmod, TestClient(appmod.app)


def post(client, body, ip="198.51.100.7"):
    data = body if isinstance(body, (bytes, str)) else json.dumps(body)
    return client.post("/register", content=data,
                       headers={"X-Forwarded-For": f"10.9.9.9, {ip}"})


def test_report_listed_and_escaped(reg):
    _, c = reg
    r = post(c, GOOD)
    assert r.status_code == 200 and r.text == "ok latest=2.15.0\n"
    page = c.get("/").text
    assert "NODEA-4" in page and "&lt;b&gt;Op&lt;/b&gt;" in page
    assert "<b>Op</b>" not in page
    assert ">update<" in page          # 2.14.0 older than latest 2.15.0
    n = c.get("/nodes.json").json()["nodes"]
    assert n[0]["callsign"] == "NODEA-4" and n[0]["links"] == {"axudp": 3, "kiss": 2}
    assert "ip" not in n[0]


def test_second_report_within_hour_429(reg):
    _, c = reg
    assert post(c, GOOD).status_code == 200
    assert post(c, GOOD).status_code == 429


@pytest.mark.parametrize("field", ["flexnet_version", "linbpq_version"])
def test_upgrade_within_hour_accepted(reg, field):
    _, c = reg
    assert post(c, GOOD).status_code == 200
    assert post(c, {**GOOD, field: "9.9.9", "destinations": 7}).status_code == 200
    n = c.get("/nodes.json").json()["nodes"][0]
    assert n[field] == "9.9.9" and n["destinations"] == 7
    assert post(c, {**GOOD, field: "9.9.9"}).status_code == 429


def test_lowercase_call_normalised(reg):
    _, c = reg
    assert post(c, {**GOOD, "callsign": "nodeb"}).status_code == 200
    assert c.get("/nodes.json").json()["nodes"][0]["callsign"] == "NODEB"


@pytest.mark.parametrize("field,value", [
    ("callsign", "NODEA-16"), ("callsign", "X"), ("callsign", "NODE A"),
    ("flexnet_version", "two"), ("os", "dos"), ("roles", ["admin"]),
    ("destinations", -1), ("destinations", True), ("locator", "45.1:9.2"),
    ("info", "x" * 81), ("info", "line\nbreak"), ("links", {"axudp": "3"}),
])
def test_invalid_rejected(reg, field, value):
    _, c = reg
    r = post(c, {**GOOD, field: value})
    assert r.status_code == 400
    assert c.get("/nodes.json").json()["nodes"] == []


def test_not_json_and_too_large(reg):
    _, c = reg
    assert post(c, b"\xff\xfe").status_code == 400
    assert post(c, "[1,2]").status_code == 400
    assert post(c, json.dumps({**GOOD, "pad": "x" * 3000})).status_code == 413


def test_per_ip_limit(reg):
    appmod, c = reg
    for i in range(appmod.PER_IP_PER_DAY):
        post(c, {**GOOD, "callsign": f"NOD{i:03d}"})
    assert post(c, {**GOOD, "callsign": "LAST"}).status_code == 429
    assert post(c, {**GOOD, "callsign": "OTHER"}, ip="203.0.113.5").status_code == 200


def test_expiry(reg):
    appmod, c = reg
    post(c, GOOD)
    with appmod.closing(appmod.db()) as con, con:
        con.execute("UPDATE nodes SET last_seen = last_seen - ?",
                    (appmod.GREY_AFTER + 10,))
    assert c.get("/nodes.json").json()["nodes"][0]["stale"] is True
    with appmod.closing(appmod.db()) as con, con:
        con.execute("UPDATE nodes SET last_seen = last_seen - ?",
                    (appmod.DELETE_AFTER,))
    assert c.get("/nodes.json").json()["nodes"] == []


def test_no_latest_file(reg, monkeypatch, tmp_path):
    appmod, c = reg
    monkeypatch.setattr(appmod, "LATEST_FILE", tmp_path / "missing")
    assert post(c, GOOD).text == "ok\n"
