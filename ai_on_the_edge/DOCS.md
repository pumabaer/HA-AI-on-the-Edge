# AI on the Edge (Tapo)

Inoffizielle, veränderte Version von [AI-on-the-edge-device](https://github.com/jomjol/AI-on-the-edge-device). Die ausführliche Anleitung des Originals gilt auch hier: <https://jomjol.github.io/AI-on-the-edge-device-docs/>

## 1. Kamera vorbereiten

1. In der Tapo-App bei der Kamera ein **Kamera-Konto** anlegen: Kamera-Einstellungen → Erweiterte Einstellungen → Kamera-Konto. Das ist nicht das TP-Link-Konto.
2. Der Kamera im Router eine feste IP-Adresse geben.
3. Die Kamera so aufstellen, dass der Zähler groß, scharf und ohne Spiegelungen im Bild ist. Viele Tapo-Kameras werden erst ab etwa 30 bis 50 cm Abstand scharf.

Akku-Modelle bieten meist kein RTSP an und funktionieren dann nicht.

## 2. Add-on einstellen

Unter „Konfiguration“ IP-Adresse, Benutzername und Passwort des Kamera-Kontos eintragen, speichern und das Add-on starten. Danach „Weboberfläche öffnen“.

| Option | Bedeutung |
|---|---|
| `camera_host` | IP-Adresse der Kamera |
| `camera_user`, `camera_password` | Kamera-Konto aus der Tapo-App |
| `camera_stream` | `stream1` = hohe Auflösung (empfohlen), `stream2` = niedrige |
| `camera_url` | Optional: vollständige Adresse, z. B. `rtsp://192.168.1.10:8554/zaehler` von go2rtc oder Frigate. Ersetzt die Angaben darüber. |

## 3. Zähler einrichten

Beim ersten Start führt der Assistent des Originals durch die Einrichtung:

1. **Reference Image**: „Create New Reference“. Unter „Show Expert Parameters“ den **Zoom** einschalten und mit *Zoom Size* (0 bis 59, größer = näher) und *Zoom Offset X/Y* den Zähler bildfüllend einstellen. Mit *Rotation angle* gerade drehen, dann speichern.
2. **Alignment**: zwei gut erkennbare, unbewegliche Stellen markieren, z. B. Schriftzüge.
3. **Digits / Analog**: Rahmen um jede Ziffer und jeden Zeiger setzen.
4. **Configuration**: Modell, Intervall und MQTT einstellen.

Wird eine Ziffer falsch gelesen, zuerst Spiegelungen und Beleuchtung verbessern, dann ein anderes Modell wählen (`dig-class100-…` statt `dig-cont-…` oder umgekehrt).

## 4. Werte in Home Assistant

In „Configuration“ den Abschnitt **MQTT** einschalten:

- Uri: `mqtt://core-mosquitto:1883` (Mosquitto-Add-on)
- Benutzer und Passwort eines Home-Assistant-Benutzers oder eines Mosquitto-Logins
- *Homeassistant Discovery* einschalten und *Meter Type* wählen, z. B. Wasser in m³

Nach „Save“ und einem Neustart über die Oberfläche (System → Reboot) erscheint das Gerät von selbst in der MQTT-Integration.

## Licht beim Fotografieren

Ein Blitz-LED gibt es nicht. Wer im Dunkeln eine Lampe schalten möchte: in „Configuration“ den Abschnitt **GPIO** einschalten und bei GPIO 4 „MQTT“ aktivieren. Das Thema `<MainTopic>/GPIO/GPIO4` meldet dann `true` vor und `false` nach jeder Aufnahme. Damit lässt sich per Automation eine Lampe schalten. Die Wartezeit bis zum Bild ist *Wait Before Taking Picture*.

## Unterschiede zum Original

- **Updates** kommen über Home Assistant. Die zip/bin-Dateien des Originals sind für den ESP32 und werden abgelehnt. Eigene Modelle (`.tflite`) lassen sich weiter hochladen.
- Belichtung, Gain und Weißabgleich regelt die Kamera selbst, diese Einstellungen haben keine Wirkung. Helligkeit, Kontrast, Sättigung, Schärfe, Effekte, Spiegeln, Zoom und Drehen funktionieren.
- WLAN-Signal und CPU-Temperatur werden als 0 gemeldet, da es sie hier nicht gibt.
- Liefert die Kamera kein Bild, wird die Runde ausgelassen und im Status „No picture from the camera“ angezeigt. Der letzte Wert bleibt stehen. In der nächsten Runde wird es wieder versucht.
- GPIO-Ausgänge gibt es nur über MQTT und REST, nicht als Pins.

## Dateien und Sicherung

Der Inhalt der „SD-Karte“ (Konfiguration, Modelle, Logs, Bilder) liegt im Ordner `addon_configs/…_ai_on_the_edge` und ist in den Sicherungen von Home Assistant enthalten.

## Direkter Zugriff im Netzwerk

Für die REST-Schnittstelle (`/json`, `/value`, …) kann unter „Netzwerk“ ein Port vergeben werden, z. B. 8099. **Ohne Passwort ist die Oberfläche dann für jeden im Netzwerk offen.** Ein Passwort lässt sich in der Datei `wlan.ini` mit `http_username` und `http_password` setzen. Es wird dann auch in der Seitenleiste abgefragt.

## Hilfe

- **401 Unauthorized** im Protokoll: Benutzername oder Passwort des Kamera-Kontos stimmt nicht.
- **Connection refused / timed out**: IP-Adresse prüfen. Bei manchen Modellen muss in der Tapo-App unter „Tapo Lab“ die Kompatibilität mit Drittanbietern erlaubt sein.
- Ist die Kamera nicht erreichbar, kann der Start etwa eine halbe Minute länger dauern.
