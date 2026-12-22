# HA-AI-on-the-Edge

[AI-on-the-edge-device](https://github.com/jomjol/AI-on-the-edge-device) als Home Assistant Add-on. Das Bild des Zählers kommt von einer Tapo-Kamera statt von einer ESP32-CAM. Oberfläche, Erkennung, Modelle, MQTT, InfluxDB, Webhook und REST-Schnittstelle sind die des Originals.

**Dies ist eine inoffizielle, veränderte Version.** Sie stammt nicht von den Autoren des Originals und wird von ihnen nicht unterstützt.

## Installation

**Über den Add-on-Store** (nur wenn dieses Repository öffentlich ist):
Einstellungen → Add-ons → Add-on-Store → ⋮ → Repositories → `https://github.com/pumabaer/HA-AI-on-the-Edge` hinzufügen, dann „AI on the Edge (Tapo)“ installieren.

**Als lokales Add-on** (geht immer):
den Ordner `ai_on_the_edge` in den Ordner `addons` von Home Assistant kopieren (z. B. mit dem Samba-Add-on), im Add-on-Store ⋮ → „Nach Updates suchen“, dann unter „Lokale Add-ons“ installieren.

Das Programm wird bei der Installation auf dem eigenen Gerät gebaut. Das dauert einige Minuten, auf einem Raspberry Pi auch deutlich länger.

Einrichtung: siehe [Dokumentation](ai_on_the_edge/DOCS.md).

## Lizenz

Es gilt unverändert die [Lizenz des Originals](ai_on_the_edge/app/upstream/Licence.md): private, nicht kommerzielle Nutzung ist frei, kommerzielle Nutzung braucht eine Lizenz des Rechteinhabers. Original und Autoren: <https://github.com/jomjol/AI-on-the-edge-device>.
Mitgelieferte Teile anderer Projekte (TensorFlow Lite Micro, esp32-camera) stehen unter ihren eigenen Lizenzen, die jeweils beiliegen.

---

*English: Unofficial, modified version of AI-on-the-edge-device as a Home Assistant add-on. The picture comes from a Tapo camera (RTSP) instead of an ESP32-CAM. Private, non-commercial use only, see the original licence.*
