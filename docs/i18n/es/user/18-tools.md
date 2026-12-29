<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->

# El menú Herramientas

Pulsa **OK** y luego **6**. Este capítulo cuenta para qué sirve cada herramienta y enlaza con la página que la explica
entera (en inglés). La radio muestra solo las que lleva su imagen, y atenúa las que necesitan algo que no tiene: la
[referencia de radios](23-radios.md) y la [tabla de funciones](../feature-matrix.md) dicen qué lleva cada una.

Casi todas escuchan con el único receptor de la radio. Mientras una de esas está abierta no oyes tu canal; **Atrás** lo
devuelve.

## Escuchar otras cosas

| Herramienta | Qué es | Qué hace falta |
|---|---|---|
| **Radio FM** | Emisoras comerciales, con su nombre y su texto (RDS) y 20 memorias. [Más](07-channels-zones-vfo.md#fm-radio) | Una emisora que llegue |
| **SSB y CW** | Banda lateral, el modo de voz de los radioaficionados en HF y a larga distancia. También escribe en texto el Morse y el RTTY. [Más](18-listening-tools.md#ssb-and-cw) | En 27, 28 y 50 MHz, una antena para esa banda |
| **FT8** | Los mensajes de estaciones FT8 de aficionado y a qué distancia están, con un registro que puedes pasar al ordenador. [Más](18-listening-tools.md#ft8) | El reloj en hora al segundo |
| **SSTV** | Imágenes enviadas como sonido por un canal FM: las mandan radioaficionados y, a veces, la estación espacial en 145,800 MHz. [Más](12-scan.md#sstv-pictures) | Tener antes el canal o el VFO en la frecuencia |
| **TETRA** | Voz de redes TETRA y modo directo, solo recepción. [Más](24-tetra.md) | Las tablas de voz, que se añaden al instalar |

## Recibir datos

| Herramienta | Qué es | Qué hace falta |
|---|---|---|
| **Barcos AIS** | Qué barcos tienes alrededor, dónde están y hacia dónde van. [Más](18-listening-tools.md) | El mar a la vista |
| **DSC marino** | Las llamadas digitales que hacen los barcos en el canal 70 antes de hablar. No sirve como escucha de seguridad. [Más](18-listening-tools.md) | El mar a la vista, y paciencia |
| **Aviones ACARS** | Mensajes de texto cortos entre los aviones de línea y tierra. [Más](18-listening-tools.md) | Aviones o un aeropuerto a la vista |
| **TETRAPOL** | Las llamadas de grupo de una red TETRAPOL, y la voz de las que van en claro. [Más](18-listening-tools.md#tetrapol) | Una red en 390-400 MHz a tu alcance |
| **Balizas 406** | Las balizas de socorro de barcos, aviones y personas, y sus autopruebas. [Más](18-listening-tools.md#406-beacons) | Una baliza a pocos kilómetros |
| **Meteo 433** | Las lecturas de termómetros inalámbricos y estaciones meteorológicas de casa: las tuyas y las de los vecinos. [Más](18-listening-tools.md) | Estar a unas decenas de metros y esperar unos minutos |
| **LoRa APRS** | Las estaciones de aficionado de la red LoRa APRS en 433,775 MHz. También envía tu posición y mensajes. [Más](18-listening-tools.md#lora-aprs) | Una pasarela LoRa APRS cerca; para emitir, licencia y tu indicativo |
| **Busca** | Un buscapersonas de DAPNET, la red de mensajes de los radioaficionados: avisos para ti, noticias y la hora. [Más](18-pager.md) | Un transmisor de DAPNET cerca y tu número de busca |

Junto a un ordenador o un cargador la radio oye mucho menos: aléjala, y ponla cerca de una ventana o al aire libre.

## Explorar

| Herramienta | Qué es |
|---|---|
| **Escanear** | Recorre los canales de la zona, o la banda en el VFO, y se para donde alguien habla. [Más](12-scan.md) |
| **Panorama** | El espectro y la cascada alrededor de tu frecuencia, para ver dónde hay señales. [Más](12-scan.md#panorama) |
| **Satélite** | Cuándo pasa cada satélite de FM y hacia dónde mirar; mientras sigues uno, corrige la frecuencia (Doppler). Antes hay que cargar los satélites desde la web. [Más](18-satellite.md) |

## Posición, repetidores y enlaces

| Herramienta | Qué es |
|---|---|
| **Posición** | Lo que sabe el GPS: coordenadas, altura, velocidad, satélites y tu locator. [Más](13-aprs.md#gps-status) |
| **APRS** | Envía tu posición a otros radioaficionados y muestra la suya. [Más](13-aprs.md) |
| **Roaming** | Cambia sola al repetidor DMR de tu red que mejor oyes. [Más](09-dmr.md#roaming) |
| **Hotspot** | La radio como módem de un hotspot, conectada a un ordenador. [Más](14-hotspot.md) |
| **Repetidor de 1 frec** | La radio repite DMR en una sola frecuencia: escucha en un slot y repite en el otro. Experimental. [Más](14-hotspot.md#standalone-sfr) |
| **Red USB** | La conexión USB como red en vez de puerto serie. [Más](15-usb-network.md) |
| **Zonas/Can recibidos** | La zona o los canales que te ha enviado otra radio. Solo aparece cuando hay algo que aceptar |

## Utilidades

| Herramienta | Qué es |
|---|---|
| **Mando OOK** | Un mando sencillo de 433 MHz de código fijo, para una lámpara, un relé o una puerta tuyos. En las radios con reloj puede enviarse a una hora. [Más](18-ook-remote.md) |
| **Reloj** | La hora en la barra de arriba. La necesitan el FT8 y los temporizadores del mando. Se pone a mano; también la ponen la página de arranque rápido del GPS, una emisora FM con RDS o la red del busca |
| **Diagnóstico** | Lecturas técnicas para buscar una avería. [Más](20-troubleshooting.md#diagnostics) |

## Por dónde empezar

- **Sin preparar nada:** Radio FM, Panorama y Meteo 433.
- **Cerca del mar o de un aeropuerto:** Barcos AIS y Aviones ACARS, en un balcón y con la antena de serie.
- **Con unos minutos en la web:** Satélite, después de cargar los satélites.
- **Con una antena para 10 o 6 metros:** SSB y CW, y FT8.
- **Para guardar lo recibido:** la página **Herramientas > Lo que ha oído tu radio** de la web guarda las imágenes de
  SSTV y el registro de FT8. [Más](18-listening-tools.md#take-it-to-your-computer)
