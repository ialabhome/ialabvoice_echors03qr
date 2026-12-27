# IALABVOICE · tu Echo Dot 2 como oído y voz de IALABHOME

Convierte un **Echo Dot de 2.ª generación (2016, modelo RS03QR)** en el oído y la voz de tu IALABHOME. Todo se queda en casa:
el Echo oye, IALABHOME entiende, hace la orden y contesta con su voz por el altavoz del Echo.

> «IALAB, enciende la luz del salón» · «IALAB, ¿qué temperatura hace fuera?» · «IALAB, ¿cuánto dan las placas?»

## ⚠️ Riesgo de dejar el Echo inservible (brick): léelo antes

Esto **no es un programa normal**: para meter IALABVOICE hay que desbloquear el Echo y cambiar su sistema. Puede salir mal.

- **El desbloqueo (amonet) y la carga del Fire OS pueden dejar el Echo muerto (brick)** si se corta la luz, se mueve el
  cable USB, el cable es malo o el Echo no es exactamente un **RS03QR (Echo Dot 2.ª gen., 2016)**. Casi siempre se puede
  recuperar repitiendo el desbloqueo (el hilo de XDA explica cómo), pero **no está garantizado**.
- **Se borran los datos del Echo** (`wipe data`): después hay que volver a configurar Alexa en su app.
- Se cambia la política de seguridad del sistema (`/sepolicy`) y el arranque (`/system/etc/init`). Si falla, el Echo
  puede no arrancar hasta repetir el paso desde TWRP.
- **Pierdes la garantía** y Amazon no da soporte a un Echo modificado. Las actualizaciones de Amazon quedan cortadas
  (si una se colara, podría deshacer el desbloqueo).
- Úsalo **solo con tu propio Echo** y **bajo tu responsabilidad**. Si no estás dispuesto a perder el Echo, no lo hagas.

El instalador lo vuelve a avisar y no hace nada peligroso sin que escribas **ACEPTO**.

## Dos modos (se cambian hablando)

| Modo | Qué hace |
|---|---|
| **dual** | Alexa e IALAB conviven en el mismo Echo, cada una con su nombre. «Alexa, pon música» sigue igual. IALAB oye con los 7 micrófonos a la vez y aparta el sonido del altavoz: te entiende aunque Alexa esté poniendo música. |
| **simple** | Solo IALAB. Alexa y todo lo de Amazon quedan parados; IALAB oye y habla directamente por el chip del Echo y el Echo no sale de tu red. |

Di **«IALAB, modo simple»** o **«IALAB, modo dual»** y cambia solo.

## Qué necesitas

- La máquina con IALABHOME (Linux), con conexión a Internet durante la instalación.
- El Echo Dot 2 y un cable **micro-USB de datos** (no uno solo de carga), más su cargador.
- Tres ficheros que **no vienen con IALABHOME** (son de Amazon y de la gente de XDA). Bájalos con el navegador a tu carpeta
  *Descargas* o a un pincho USB; el instalador los encuentra y comprueba que son los buenos:
  - `amonet-biscuit-v2.0.1.zip` y `boot-root.zip`: adjuntos del primer mensaje de
    <https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-2nd-gen-2016-biscuit.4761416/>
  - `update-kindle-biscuit_puffin-NS65741_user_8146_0013222531716.bin` (Fire OS de Amazon):
    <https://ftvdb.com/echo/firmware/com.amazon.biscuit.android.os/8ca06ee4ef2806c974d2944b7fadd543-13222531716-fire-os-6574-1-ns65741-8146-2026-09-17/>

  Si tu Echo ya está desbloqueado y con root, solo hace falta `boot-root.zip`.

## Cómo se hace

Copia esta carpeta a la máquina de IALABHOME, enchufa el Echo por USB y, dentro de la carpeta, escribe:

```
sudo bash instalar_echo.sh
```

Te lleva paso a paso: desbloqueo (te dice qué botón pulsar), Fire OS, root, IALABVOICE, el permiso en tu casa, la Wi-Fi del
Echo y el modo. Tarda unos 20 minutos. Cada paso mira si ya está hecho, así que si algo se corta **vuelve a ejecutarlo**.

**Durante el desbloqueo no desenchufes nada** (pasados los 10 s de margen que da).

## Bueno saber

- Se dice todo seguido: «IALAB, apaga la luz del despacho». El anillo se enciende cuando la oye.
- El Echo solo va con Wi-Fi de **2,4 GHz**.
- En modo dual Alexa sigue saliendo a Internet (lo necesita); las actualizaciones de Amazon quedan anuladas por el root.
- El nombre, cómo suena y las preguntas propias se cambian en IALABHOME: **Ajustes → Voz**.
- Para quitarlo del Echo: borrar `/system/etc/init/ialabvoice.rc` y la carpeta `/data/local/ialabvoice`.
- El instalador guarda la política de seguridad original del Echo en `/data/local/ialabvoice/sepolicy.antes_ialabvoice`.

## Qué es de quién

- `al_echo/ialabvoice`, `al_echo/como`, los scripts y `fuente/` son de IALABHOME (`fuente/compilar.sh` los compila con el
  NDK de Google).
- amonet y boot-root: de sus autores en XDA (R0rt1z2, k4y0z, xyz). Fire OS: de Amazon. Vosk y su modelo en español:
  Alpha Cephei (Apache 2.0), los baja el instalador de sus sitios oficiales.
- IALABVOICE usa los programas de audio que ya trae el Echo (no se copia ni se reparte nada de Amazon).

## Si la casa cambia de dirección

No hay que hacer nada: si IALABHOME deja de contestar, el Echo la busca en tu red y se queda con la que reconoce su permiso
(el token que crea el instalador).
