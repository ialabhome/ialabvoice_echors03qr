#!/bin/bash
# IALABVOICE · convierte un Echo Dot 2 (2016, modelo RS03QR, «biscuit») en el oído y la voz de esta IALABHOME.
# Se ejecuta en la máquina de IALABHOME, con el Echo enchufado por su micro-USB, desde la carpeta de este kit:
#   sudo bash instalar_echo.sh
# Cada paso mira antes si ya está hecho, así que se puede repetir sin miedo (y sirve para un Echo ya convertido).
# Lo de Amazon y lo de otros NO viene con IALABHOME: el script dice dónde bajarlo y comprueba que es el bueno.
set -u
KIT=$(cd "$(dirname "$0")" && pwd)
# la casa: donde corre el servicio ialabhome (o CASA=/ruta si está en otro sitio); el kit va aparte, fuera de IALABHOME
CASA=${CASA:-$(systemctl show -p WorkingDirectory --value ialabhome 2>/dev/null)}; CASA=${CASA:-/opt/ialabhome}
B=$'\e[1m'; V=$'\e[32m'; R=$'\e[31m'; A=$'\e[33m'; N=$'\e[0m'
ok()   { echo "  ${V}✔${N} $*"; }
paso() { echo; echo "${B}== $*${N}"; }
aviso(){ echo "  ${A}!${N} $*"; }
falla(){ echo "  ${R}✘ $*${N}"; exit 1; }
pregunta() { local r; read -r -p "  $1 [$2]: " r; echo "${r:-$2}"; }
adb() { command adb "$@" </dev/null; }     # que adb no se coma lo que escribes en el teclado

# --- lo que hace falta de fuera (versión probada; otra versión no vale) ---
AMONET=amonet-biscuit-v2.0.1.zip;  AMONET_SHA=ea9cada067783a0d83f025bdd669fd5689148f555054475c7c70c634c542f3b5
ROOT=boot-root.zip;                ROOT_SHA=de49cc88b27a8e77cf97cf0156bee50e4ddc0e116c41aaede06b494e38397be0
FW=update-kindle-biscuit_puffin-NS65741_user_8146_0013222531716.bin
FW_SHA=90832e86498c5e803974c30359aea71c1129757be0ddc59d831a94b27f81487f
XDA=https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-2nd-gen-2016-biscuit.4761416/
FTVDB=https://ftvdb.com/echo/firmware/com.amazon.biscuit.android.os/8ca06ee4ef2806c974d2944b7fadd543-13222531716-fire-os-6574-1-ns65741-8146-2026-09-17/
VOSK_URL=https://repo1.maven.org/maven2/com/alphacephei/vosk-android/0.3.47/vosk-android-0.3.47.aar
VOSK_SHA=e3b82bb877753569f5e5f007807e4bc6165c34ba04e772d1df93552af0d27ffa
MODELO_URL=https://alphacephei.com/vosk/models/vosk-model-small-es-0.42.zip
MODELO_SHA=09b239888f633ef2f0b4e09736e3d9936acfd810bc65d53fad45261762c6511f
D=/data/local/ialabvoice
TMP=/var/tmp/ialabvoice; mkdir -p /var/tmp/ialabvoice

[ "$(id -u)" = 0 ] || falla "ejecútalo con sudo: sudo $0"
echo "${B}IALABVOICE${N} · tu Echo Dot 2 como oído de IALABHOME ($CASA)"

# ---------------------------------------------------------------------------------------------------------------
paso "1. Herramientas"
falta=(); for h in adb unzip curl sha256sum; do command -v $h >/dev/null || falta+=($h); done
if [ ${#falta[@]} -gt 0 ]; then
  apt-get install -y adb unzip curl coreutils >/dev/null 2>&1 || falla "no he podido instalar: ${falta[*]}"
fi
ok "adb, unzip, curl"
# el puerto serie del desbloqueo no lo debe tocar nadie más
systemctl stop ModemManager 2>/dev/null; systemctl disable ModemManager 2>/dev/null
cat > /etc/udev/rules.d/51-ialabvoice-echo.rules <<'U'
SUBSYSTEM=="usb", ATTR{idVendor}=="0e8d", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="1949", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="18d1", MODE="0666"
U
udevadm control --reload-rules 2>/dev/null; ok "acceso USB al Echo"

# ---------------------------------------------------------------------------------------------------------------
buscar() {   # buscar <nombre> <sha256>: lo busca en Descargas, en los pinchos USB y aquí; deja la ruta en $HALLADO
  local f h
  HALLADO=""
  for f in "$TMP/$1" "$KIT/descargas/$1" /home/*/Descargas/"$1" /home/*/Downloads/"$1" /root/Descargas/"$1" /root/Downloads/"$1" /media/*/*/"$1" /media/*/"$1" /mnt/*/"$1"; do
    [ -f "$f" ] || continue
    h=$(sha256sum "$f" | cut -d' ' -f1)
    [ "$h" = "$2" ] && { HALLADO=$f; return 0; }
    aviso "$f no es el bueno (otra versión no vale)"
  done
  return 1
}
estado_echo() {   # sistema | recuperacion | nada
  case "$(adb get-state 2>/dev/null)" in device) echo sistema;; recovery) echo recuperacion;; *) echo nada;; esac
}
con_root() { [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" = 0 ]; }
arrancado() { for i in $(seq 1 90); do [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && return 0; sleep 2; done; return 1; }

paso "2. El Echo"
adb start-server >/dev/null 2>&1
E_ESTADO=$(estado_echo)
if [ "$E_ESTADO" = nada ]; then
  echo "  Enchufa el micro-USB del Echo a esta máquina (cable de datos, no solo de carga) y su cargador."
  echo "  Si el Echo está de fábrica no lo verás aún: el paso 4 lo despierta. Pulsa Enter para seguir."
  read -r _
  E_ESTADO=$(estado_echo)
fi
YA_ROOT=0; [ "$E_ESTADO" = sistema ] && con_root && YA_ROOT=1
case "$E_ESTADO-$YA_ROOT" in
  sistema-1) ok "Echo ya desbloqueado y con root: me salto el desbloqueo";;
  recuperacion-*) ok "Echo en TWRP (anillo blanco): me salto el desbloqueo";;
  *) ok "Echo de fábrica (o sin USB): hará falta desbloquearlo";;
esac

# --- antes de tocar nada: el riesgo, y que lo acepte por escrito ---
echo
echo "  ${R}${B}⚠  RIESGO DE BRICK (Echo inservible)${N}"
if [ $YA_ROOT = 0 ]; then
  echo "  Se va a DESBLOQUEAR el Echo (amonet), BORRAR sus datos y cargar el Fire OS en las dos ranuras."
  echo "  Si se corta la luz, se mueve el USB o el Echo no es un RS03QR, puede quedar MUERTO. Casi siempre se"
  echo "  recupera repitiendo el desbloqueo, pero NO está garantizado. Pierdes la garantía; Alexa hay que configurarla otra vez."
fi
echo "  Se cambia la seguridad del sistema (/sepolicy) y el arranque (/system/etc/init): si falla, puede no arrancar"
echo "  hasta repetirlo desde TWRP. Solo con TU Echo y bajo TU responsabilidad (lee LEEME.md)."
[ "$(pregunta "Escribe ACEPTO para seguir (cualquier otra cosa sale sin tocar nada)" "")" = ACEPTO ] || { echo "  No se ha tocado nada."; exit 0; }

paso "3. Lo que hay que bajar a mano (Amazon y XDA piden un clic)"
necesita=(); [ $YA_ROOT = 1 ] || necesita+=("$AMONET|$AMONET_SHA|$XDA (adjunto del primer mensaje)" "$FW|$FW_SHA|$FTVDB")
necesita+=("$ROOT|$ROOT_SHA|$XDA (adjunto del primer mensaje)")
F_AMONET=""; F_FW=""; F_ROOT=""
while :; do
  faltan=0
  for n in "${necesita[@]}"; do
    IFS='|' read -r f s u <<< "$n"
    if buscar "$f" "$s"; then
      ok "$f"
      case "$f" in "$AMONET") F_AMONET=$HALLADO;; "$FW") F_FW=$HALLADO;; "$ROOT") F_ROOT=$HALLADO;; esac
    else faltan=1; echo "  ${A}falta${N} $B$f$N"; echo "        $u"; fi
  done
  [ $faltan = 0 ] && break
  echo "  Bájalos con el navegador a tu carpeta Descargas (o a un pincho USB) y pulsa Enter. Ctrl+C para salir."
  read -r _
done

# ---------------------------------------------------------------------------------------------------------------
if [ $YA_ROOT = 0 ] && [ "$(estado_echo)" != recuperacion ]; then
  paso "4. Desbloqueo (amonet)"
  rm -rf /var/tmp/ialabvoice/amonet; unzip -q -o "$F_AMONET" -d /var/tmp/ialabvoice/amonet
  dir=$(dirname "$(find /var/tmp/ialabvoice/amonet -name fastbrick.sh | head -1)")
  [ -f "$dir/fastbrick.sh" ] || falla "no encuentro fastbrick.sh dentro de $AMONET"
  chmod +x "$dir"/*.sh 2>/dev/null
  echo "  Ahora:"
  echo "   1. Desenchufa el cargador del Echo."
  echo "   2. Mantén pulsado el botón de acción (el del punto «•») y vuelve a enchufar el cargador."
  echo "   3. Suelta cuando el anillo se ponga VERDE."
  echo "   4. Cuando lo pregunte, escribe YES."
  echo "  ${R}${B}NO desenchufes NADA cuando haya empezado (pasados los 10 s de margen).${N}"
  (cd "$dir" && ./fastbrick.sh) || falla "el desbloqueo no ha terminado bien; mira el hilo de XDA: $XDA"
  echo "  Esperando a que arranque TWRP (anillo blanco)…"
  for i in $(seq 1 120); do [ "$(estado_echo)" = recuperacion ] && break; sleep 2; done
  [ "$(estado_echo)" = recuperacion ] || falla "no veo TWRP; desenchufa y enchufa el cargador manteniendo Volumen + (sube)"
  ok "TWRP en marcha"
fi

if [ $YA_ROOT = 0 ]; then
  paso "5. Fire OS de Amazon en las dos ranuras"
  [ "$(estado_echo)" = recuperacion ] || { adb reboot recovery; for i in $(seq 1 60); do [ "$(estado_echo)" = recuperacion ] && break; sleep 2; done; }
  [ "$(estado_echo)" = recuperacion ] || falla "no veo TWRP"
  adb shell twrp wipe cache >/dev/null; adb shell twrp wipe data >/dev/null
  adb push "$F_FW" /sdcard/update.zip >/dev/null || falla "no se ha copiado el Fire OS"
  adb shell twrp install /sdcard/update.zip | tail -1
  adb shell 's=$(bcbtool get_active); case $s in a) bcbtool set_active b;; b) bcbtool set_active a;; esac'
  adb reboot recovery; sleep 5
  for i in $(seq 1 60); do [ "$(estado_echo)" = recuperacion ] && break; sleep 2; done
  adb shell twrp install /sdcard/update.zip | tail -1
  ok "Fire OS en las dos ranuras"

  paso "6. Root (y adiós a las actualizaciones de Amazon)"
  adb push "$F_ROOT" /sdcard/boot-root.zip >/dev/null
  adb shell twrp install /sdcard/boot-root.zip | tail -2
  adb reboot
  echo "  Arrancando el Echo (unos 2 min)…"
  for i in $(seq 1 120); do [ "$(estado_echo)" = sistema ] && break; sleep 2; done
  arrancado
  con_root || falla "el Echo no tiene root; si no aparece por USB, desenchufa y enchufa su cargador y vuelve a ejecutar esto"
  ok "root"
fi

# ---------------------------------------------------------------------------------------------------------------
paso "7. IALABVOICE en el Echo"
[ "$(estado_echo)" = sistema ] || falla "el Echo no está arrancado (por USB)"
arrancado || falla "el Echo no termina de arrancar"
bajar() {   # bajar <url> <fichero> <sha256>
  if [ -f "$TMP/$2" ] && [ "$(sha256sum "$TMP/$2" | cut -d' ' -f1)" = "$3" ]; then return 0; fi
  curl -fsSL -o "$TMP/$2.parte" "$1" || return 1
  [ "$(sha256sum "$TMP/$2.parte" | cut -d' ' -f1)" = "$3" ] || return 1
  mv "$TMP/$2.parte" "$TMP/$2"
}
bajar "$VOSK_URL" vosk.aar "$VOSK_SHA" || falla "no he podido bajar Vosk ($VOSK_URL)"
bajar "$MODELO_URL" modelo.zip "$MODELO_SHA" || falla "no he podido bajar el modelo de voz ($MODELO_URL)"
ok "Vosk y el modelo en español (comprobados)"
rm -rf /var/tmp/ialabvoice/v; mkdir -p /var/tmp/ialabvoice/v
unzip -q -o -j "$TMP/vosk.aar" jni/armeabi-v7a/libvosk.so -d "$TMP/v"
unzip -q -o "$TMP/modelo.zip" -d "$TMP/v" && mv "$TMP/v/vosk-model-small-es-0.42" "$TMP/v/modelo"
unzip -q -o -j "$F_ROOT" patch/magiskpolicy32 -d "$TMP/v" || falla "no encuentro magiskpolicy32 en $ROOT"
adb shell "mkdir -p $D" >/dev/null
if adb shell "[ -d $D/modelo ] && echo si" | grep -q si; then ok "el modelo ya estaba"; else adb push "$TMP/v/modelo" $D/ >/dev/null && ok "modelo copiado"; fi
adb push "$TMP/v/libvosk.so" "$TMP/v/magiskpolicy32" $D/ >/dev/null
adb shell "[ -f $D/ialabvoice ] && cp $D/ialabvoice $D/ialabvoice.antes" >/dev/null 2>&1
adb push "$KIT/al_echo/ialabvoice" "$KIT/al_echo/como" "$KIT/al_echo/arranca.sh" "$KIT/al_echo/red.sh" "$KIT/al_echo/ialabvoice.rc" \
         "$KIT/al_echo/lanzar_mixer" "$KIT/al_echo/libgancho.so" "$KIT/al_echo/mixer_gancho.sh" $D/ >/dev/null || falla "no se ha copiado el programa"
# el gancho (modo dual): el mixer de Amazon con libgancho deja los 7 micros y lo que suena a IALABVOICE; Alexa no nota nada
adb shell "cd $D && chmod 755 ialabvoice como magiskpolicy32 lanzar_mixer mixer_gancho.sh && chmod 644 libvosk.so ialabvoice.rc libgancho.so && chcon u:object_r:system_file:s0 libgancho.so && rm -f mixer_ialab && chown -R 5100 modelo && chown 5100 ." >/dev/null
ok "programa copiado"
# la regla que deja a init arrancar IALABVOICE al encender (sobre la política que ya trae el root)
REGLA='allow init su process { transition siginh rlimitinh noatsecure }'
adb shell "cd $D && cp -n /sepolicy sepolicy.antes_ialabvoice; ./magiskpolicy32 --load /sepolicy --save sepolicy.nueva '$REGLA' && ./magiskpolicy32 --load sepolicy.nueva --save /dev/null >/dev/null 2>&1 && mount -o rw,remount / && cp sepolicy.nueva /sepolicy && chmod 644 /sepolicy && cp ialabvoice.rc /system/etc/init/ialabvoice.rc && chmod 644 /system/etc/init/ialabvoice.rc; mount -o ro,remount /; ./magiskpolicy32 --live '$REGLA'" >/dev/null
adb shell "[ -f /system/etc/init/ialabvoice.rc ] && echo si" | grep -q si || falla "no se ha podido poner el arranque solo"
ok "arranca solo al encender"

# ---------------------------------------------------------------------------------------------------------------
paso "8. La casa"
cd "$CASA" || falla "no encuentro IALABHOME en $CASA"
# lo que se escriba en datos/ se devuelve después al usuario con el que corre IALABHOME
DUENO=$(systemctl show -p User --value ialabhome 2>/dev/null); [ -n "$DUENO" ] || DUENO=$(stat -c %U "$CASA/datos" 2>/dev/null || echo root)
PY="$CASA/venv/bin/python"
touch /var/tmp/ialabvoice/marca
devolver() { find "$CASA/datos" -newer /var/tmp/ialabvoice/marca -exec chown "$DUENO": {} + 2>/dev/null; }
PUERTO=$("$PY" -c "from home import config; print(int(config.leer().get('puerto') or 8124))" 2>/dev/null || echo 8124)
IP=$(ip -4 route get 1.1.1.1 2>/dev/null | sed -n 's/.* src \([0-9.]*\).*/\1/p')
[ -n "$IP" ] || IP=$(hostname -I | cut -d' ' -f1)
NOMBRE=$(pregunta "Nombre de este Echo (sale en la historia de la casa)" "Echo Dot")
TOKEN=$("$PY" - "IALABVOICE · $NOMBRE $(date +%d%m%H%M)" <<'P'
import sys
from home import acceso
print(acceso.crear_token(sys.argv[1])["token"])
P
) || { devolver; falla "no he podido crear el permiso (token) en IALABHOME"; }
devolver
ok "permiso para el Echo creado (Ajustes → Tokens)"
ACTIVA=$("$PY" -c "from home import integraciones; print(1 if integraciones.activa('voz') else 0)" 2>/dev/null || echo 0)
if [ "$ACTIVA" = 0 ]; then
  # la casa piensa y habla; el oído es el Echo («ninguno» = esta máquina no escucha por su cuenta)
  "$PY" -c "from home import integraciones; d=dict(integraciones.datos('voz')); d.setdefault('micro','ninguno'); d['pitido']='no'; integraciones.guardar('voz', True, d)" \
    || { devolver; falla "no he podido activar la Voz"; }
  devolver
  systemctl restart ialabhome 2>/dev/null
  ok "Voz activada en IALABHOME (la primera vez baja la voz y el oído, ~100 MB)"
else
  ok "la Voz de IALABHOME ya estaba activada"
fi
MODO=$(pregunta "Modo: dual = Alexa e IALAB juntas; simple = solo IALAB, sin Amazon" "dual")
[ "$MODO" = simple ] || MODO=dual
# canal=siete: en dual oye con los 7 micros (haz que apaga la música de Alexa); en simple se usa el chip solo
printf 'casa=%s\npuerto=%s\ntoken=%s\naparato=%s\nmodo=%s\ncanal=siete\n' "$IP" "$PUERTO" "$TOKEN" "$NOMBRE" "$MODO" > "$TMP/ialabvoice.conf"
adb push "$TMP/ialabvoice.conf" $D/ialabvoice.conf >/dev/null
shred -u /var/tmp/ialabvoice/ialabvoice.conf 2>/dev/null || rm -f /var/tmp/ialabvoice/ialabvoice.conf
adb shell "chown 5100 $D/ialabvoice.conf; chmod 600 $D/ialabvoice.conf" >/dev/null
ok "el Echo hablará con $IP:$PUERTO, modo $MODO"

# ---------------------------------------------------------------------------------------------------------------
paso "9. Wi-Fi del Echo"
WS="wpa_cli -i wlan0 -p /data/misc/wifi/sockets status"
if adb shell "$WS 2>/dev/null" | grep -q "^wpa_state=COMPLETED"; then
  ok "ya está en la Wi-Fi ($(adb shell "$WS" | sed -n 's/^ssid=//p' | tr -d '\r'))"
else
  echo "  El Echo solo funciona en 2,4 GHz. Lo que escribas se ve (para que no te equivoques)."
  SSID=$(pregunta "Nombre de la Wi-Fi (respeta mayúsculas)" "")
  PSK=$(pregunta "Clave de la Wi-Fi" "")
  printf '%s\n%s\n' "$SSID" "$PSK" > "$TMP/wifi"; adb push "$TMP/wifi" $D/wifi >/dev/null; rm -f /var/tmp/ialabvoice/wifi
  adb shell "sh $D/red.sh $D/wifi" | sed 's/^/  /'
fi

# ---------------------------------------------------------------------------------------------------------------
paso "10. Arrancar y comprobar"
ANTES=$(adb shell "cat $D/ialabvoice.log 2>/dev/null | wc -l" | tr -dc 0-9); ANTES=${ANTES:-0}
nuevo() { adb shell "tail -n +$((ANTES + 1)) $D/ialabvoice.log 2>/dev/null"; }   # solo lo escrito tras reiniciar
adb reboot; echo "  Reiniciando el Echo (unos 2 min)…"
for i in $(seq 1 60); do [ "$(estado_echo)" = sistema ] || break; sleep 1; done          # que se apague de verdad
sleep 10; command adb wait-for-device </dev/null; arrancado
for i in $(seq 1 60); do nuevo | grep -q "vocabulario de la casa" && break; sleep 4; done
nuevo | tail -3 | sed 's/^/  /'
if nuevo | grep -q "vocabulario de la casa"; then
  echo; echo "${V}${B}Listo.${N} Di «IALAB, enciende la luz de …» (todo seguido). «IALAB, modo simple / modo dual» cambia de modo."
  echo "Ya puedes desenchufar el USB: el Echo solo necesita su cargador."
else
  aviso "el Echo aún no habla con la casa. Mira que IALABHOME esté en marcha y repite: sudo $0"
fi
