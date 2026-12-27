#!/system/bin/sh
# IALABVOICE: lo arranca y lo vuelve a arrancar si se cae.  Corre con el usuario del audio (puffin) y sus grupos.
# Modo (en ialabvoice.conf): dual = Alexa sigue (con su servicio de audio, el mixer, y salida a Internet);
# simple = solo IALAB: Alexa y el mixer de Amazon parados, IALAB oye y habla directo por el chip, y el Echo no sale
# de la red de casa.  Se cambia diciendo «IALAB, modo simple» / «IALAB, modo dual».
D=/data/local/ialabvoice
[ -f $D/arranca.pid ] && kill $(cat $D/arranca.pid) 2>/dev/null
for p in $(ps | grep "$D/ialabvoice$" | grep -v grep | cut -c10-15); do kill $p 2>/dev/null; done
echo $$ > $D/arranca.pid
chmod 666 /sys/bus/i2c/devices/0-003f/frame

cortafuegos() {    # $1 = abierto | casa
  iptables -D OUTPUT -j ialab_fuera 2>/dev/null; iptables -F ialab_fuera 2>/dev/null
  [ "$1" = casa ] || return 0
  iptables -N ialab_fuera 2>/dev/null
  iptables -A ialab_fuera -o lo -j RETURN
  for r in 10.0.0.0/8 172.16.0.0/12 192.168.0.0/16 224.0.0.0/4 255.255.255.255/32; do iptables -A ialab_fuera -d $r -j RETURN; done
  iptables -A ialab_fuera -j REJECT
  iptables -I OUTPUT 1 -j ialab_fuera
}

# la oreja (canal=alexa, solo en dual): lee como root el audio limpio que oye Alexa y lo pasa a ialabvoice por una tubería
oreja() {    # $1 = si | no
  [ -f $D/oreja.pid ] && { kill $(cat $D/oreja.pid) 2>/dev/null; rm -f $D/oreja.pid; }
  for p in $(ps | grep "$D/oreja" | grep -v grep | cut -c10-15); do kill $p 2>/dev/null; done
  [ "$1" = si ] || return 0
  ( trap '' HUP; while true; do $D/oreja 0 0 $D/oreja.fifo 2>/dev/null; sleep 1; done ) &    # la tubería la crea ella
  echo $! > $D/oreja.pid
}

while true; do
  MODO=$(sed -n 's/^modo=//p' $D/ialabvoice.conf | tr -d '\r')
  CANAL=$(sed -n 's/^canal=//p' $D/ialabvoice.conf | tr -d '\r')
  # los 7 micros (siete) y la oreja (alexa) van con el mixer de Amazon: solo en dual. En simple, el chip directo.
  [ "$MODO" != dual ] && { [ "$CANAL" = siete ] || [ "$CANAL" = alexa ]; } && CANAL=chip
  if [ "$MODO" = dual ]; then
    cortafuegos abierto
    start ledcontroller          # las luces de Alexa (en simple se paran)
    [ "$CANAL" = siete ] || [ "$(getprop init.svc.mixer)" = running ] || { start mixer; sleep 3; }
    # el que pinta el anillo de Alexa se queda en «escuchando» (azul parpadeando) si Alexa se paró a medias: se reinicia con ella
    if [ "$CANAL" = siete ] && [ -x $D/lanzar_mixer ] && [ -f $D/libgancho.so ]; then
      # los 7 micros: el mixer de Amazon con el gancho (copia micros y altavoz; Alexa no nota nada)
      if grep -q libgancho /proc/$(cat /data/mixer_meta/mixer.pid 2>/dev/null)/maps 2>/dev/null; then
        [ "$(getprop init.svc.puffin)" = running ] || { stop uxeventd; start puffin; sleep 2; start uxeventd; }
      else sh $D/mixer_gancho.sh si; fi
    else
      stop uxeventd; start puffin; sleep 2; start uxeventd
    fi
    if [ "$CANAL" = alexa ] && [ -x $D/oreja ]; then oreja si; else oreja no; fi
  else
    cortafuegos casa
    oreja no
    # sin Alexa, sus luces (ledcontroller y uxeventd) dejarían el anillo azul: fuera. Sin «ledctrl -c»
    stop puffin; stop uxeventd; stop ledcontroller; sleep 1; printf "%072d" 0 > /sys/bus/i2c/devices/0-003f/frame: el de Amazon deja el anillo azul; lo apaga ialabvoice al arrancar
    if [ -z "$CANAL" ] || [ "$CANAL" = chip ]; then   # el chip directo: ningún mixer (ni el del sistema ni la copia con gancho, que se llama igual)
      stop mixer; for p in $(ps | grep " /system/bin/mixer$" | cut -c10-15); do kill $p 2>/dev/null; done; sleep 1
    else [ "$(getprop init.svc.mixer)" = running ] || { start mixer; sleep 3; }; fi
  fi
  $D/como 5100 2901,1005,1000,3003,2000,1038,5002,5003,1004,3008,1026,1013 $D/ialabvoice >> $D/ialabvoice.log 2>&1
  echo "$(date) se ha parado; la arranco otra vez en 5 s" >> $D/ialabvoice.log
  # el registro no crece sin fin: se queda con lo último
  [ $(wc -c < $D/ialabvoice.log) -gt 1000000 ] && { tail -2000 $D/ialabvoice.log > $D/log.tmp; mv $D/log.tmp $D/ialabvoice.log; chown 5100 $D/ialabvoice.log; }
  sleep 5
done
