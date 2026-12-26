# XIAO-C6-Apex-CAM

Camera board for the Apex timer: a bare XIAO ESP32-C6 that starts and stops a GoPro over Bluetooth and passes its live
picture to the app. Used with [XIAO-C6-Apex](https://github.com/rnguyen144/XIAO-C6-Apex) (GPS board, firmware 1.5.0 or later)
and [apex-timer](https://github.com/rnguyen144/apex-timer) (the app). Nothing needs wiring, only USB power.

Tested at the desk without a camera: the message code, and the picture relay with a PC sending a 720p stream:
2.6 and 4 Mbit/s arrived complete, 11 to 17 ms later, with Bluetooth searching at the same time. In the first seconds after
joining, and at 6 Mbit/s, packets were lost. **Not tested yet:** a real GoPro, two boards together, a phone.

## Set up

1. `pio run -t upload`, then power the board in the car.
2. App: Setup > GoPro. The app should show the camera board.
3. Camera: Preferences > Wireless Connections > Connect Device (pairing mode). App: Pair a camera. Needed once.
4. For the live picture, switch it on in the same screen. If the app asks for it, set the camera's Wi-Fi band to 2.4 GHz: the XIAO has no 5 GHz.

Made for a HERO11 Black (firmware 1.10 or later); other GoPros from HERO9 on speak the same language. A HERO11 can't send its picture
while it records, so the picture pauses then and comes back by itself.

The light: on = recording, slow = camera connected, fast = looking for it, a blip = nothing to do.

## How it works

| | Start and stop only | With live picture |
|---|---|---|
| Network "Apex" is hosted by | GPS board | this board |
| This board | joins it as 192.168.77.2 | hosts it as 192.168.77.2 and joins the camera's Wi-Fi |
| GPS board | 192.168.77.1 | joins it, still 192.168.77.1 |

One XIAO can host one network and join another at the same time, but only on the same channel: the camera picks it, and the
other devices follow. When this board finds the GPS board's network it asks it to join (`# cam yield`).

The camera sends MPEG-TS to UDP port 8554. This board keeps the picture (sound and filler are dropped) and sends it to one
client at ws://192.168.77.2:82/, as binary messages of whole 188-byte packets.

Text lines go over UDP port 4211 to and from the GPS board, and over USB (115200 baud):

    <n>,on          connect; wakes the camera. Repeat it: after 2 minutes without, the camera is let go (not while it records)
    <n>,off         let go
    <n>,rec1 rec0   start, stop
    <n>,sleep       stop recording and turn the camera off
    <n>,pair        pair with the nearest camera in pairing mode; it replaces the one known
    <n>,host1 host0 host the network or not (remembered)
    <n>,view1 view0 live picture
    <n>,time,yyyy,mo,d,h,mi,s,offset_min,dst     set the camera's clock

`n` goes up with each command. Every status line repeats the last one taken as `ack`, so the app can send a lost one again:

    # cam fw=cam-1.0.0 ack=7 state=ready rec=0 busy=0 batt=87 left=7200 dur=0 sd=0 hot=0 band=0 host=1 view=play kbps=2510 drop=0 miss=0 name="HERO11 Black" err=""

`state`: off, unpaired, pairing, search, link, ready. `sd`: 0 good, 1 full, 2 none, 3 needs formatting, 4 busy. `drop`: kB this board
couldn't send in time; `miss`: packets that never came from the camera.

`pio run -e lab -t upload` is for desk tests: it checks the message code at start and passes on whatever arrives at port 8554.

GoPro's protocol: https://gopro.github.io/OpenGoPro/ble/ and /http/. This project is not connected with GoPro.
