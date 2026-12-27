#!/system/bin/sh
# Arranca el mixer de Amazon con el gancho de IALABVOICE (copia los 7 micros y lo que suena, sin tocar nada).
# «mixer_gancho.sh si» = con gancho · «mixer_gancho.sh no» = el mixer normal del sistema, como siempre.
D=/data/local/ialabvoice
stop puffin
kill $(cat /data/mixer_meta/mixer.pid) 2>/dev/null; stop mixer; sleep 2
if [ "$1" = si ] && [ -x $D/lanzar_mixer ] && [ -f $D/libgancho.so ]; then
  [ -f $D/mixer_ialab ] || { cat /system/bin/mixer > $D/mixer_ialab; chmod 755 $D/mixer_ialab; }
  chcon u:object_r:system_file:s0 $D/libgancho.so 2>/dev/null
  nohup $D/lanzar_mixer $D/libgancho.so > /dev/null 2>&1 &
else
  start mixer
fi
sleep 3
stop uxeventd; start puffin; sleep 2; start uxeventd
