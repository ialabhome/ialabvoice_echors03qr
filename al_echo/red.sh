#!/system/bin/sh
# IALABVOICE · une el Echo a la Wi-Fi.  Uso: red.sh <fichero: línea 1 red, línea 2 clave>  (el fichero se borra después)
CR=$(printf '\r'); { IFS= read -r SSID; IFS= read -r PSK; } < "$1"; SSID=${SSID%$CR}; PSK=${PSK%$CR}
svc wifi enable 2>/dev/null; sleep 3
W="wpa_cli -i wlan0 -p /data/misc/wifi/sockets"
$W status >/dev/null 2>&1 || { start wpa_supplicant; sleep 3; }
N=$($W add_network | tail -1)
$W set_network $N ssid $(printf %s "$SSID" | od -An -tx1 | tr -d " \n") >/dev/null
$W set_network $N psk "\"$PSK\"" | grep -q OK || { echo "clave no válida para WPA2"; exit 1; }
$W set_network $N key_mgmt WPA-PSK >/dev/null; $W enable_network $N >/dev/null; $W select_network $N >/dev/null
i=0; while [ $i -lt 25 ]; do $W status | grep -q "^wpa_state=COMPLETED" && break; sleep 1; i=$((i + 1)); done
$W status | grep -E "^(wpa_state|ssid)="
$W status | grep -q "^wpa_state=COMPLETED" || { echo "no conecta (¿clave o red?)"; $W remove_network $N >/dev/null; exit 1; }
$W save_config >/dev/null
k=0; while [ $k -lt 20 ]; do ip=$(ifconfig wlan0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p'); [ -n "$ip" ] && break; [ $k = 5 ] && start dhcpcd-wlan0; sleep 1; k=$((k + 1)); done
echo "dirección: ${ip:-ninguna}"
