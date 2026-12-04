"""Lit un port série sans redémarrer la carte. Usage : python lire_port.py COMx secondes [lettres_a_envoyer]
(lancer avec le Python de PlatformIO : %USERPROFILE%\\.platformio\\penv\\Scripts\\python.exe -I lire_port.py COM3 10)"""
import sys, time
import serial

port, duree = sys.argv[1], float(sys.argv[2])
lettres = sys.argv[3] if len(sys.argv) > 3 else ""
s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.1
s.dtr = False
s.rts = False
s.open()
time.sleep(0.3)
for c in lettres:
    s.write(c.encode()); time.sleep(0.05)
fin = time.time() + duree
while time.time() < fin:
    l = s.readline()
    if l:
        sys.stdout.write(l.decode("utf-8", errors="replace")); sys.stdout.flush()
s.close()
