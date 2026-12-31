# Accompanying code for paper "Timestamps Unchained"

## Quickstart

### Setup

0. Obtain at least two ESP32-C3 boards from Espressif
1. Clone this repository recursively (`git clone --recurse-submodules`)
2. (needed only once) Install ESP IDF: `idf/install.sh`
3. Install necessary host-side packages: `pip install pyserial matplotlib`
4. (needed every time you open a new terminal): Activate ESP IDF: `source idf/export.sh`

### Live demo for "Authenticated Party Presence" protocol

5. Flash the ESP-side application onto two ESP-32C3's: `cd esp-side/n-party-presence && idf.py flash --port /dev/ttyYOUR_FIRST_ESP_UART && idf.py flash --port /dev/ttyYOUR_SECOND_ESP_UART`
6. Run host-side live demo application - only one ESP needs to be connected to your host: `cd host-side && python3 n-party-presence.py /dev/ttyYOUR_ESP_UART SOME_LOGFILE_SUFFIX`

Note that when increasing physical distance between the ESPs, it'll take up to 30 seconds for that to be reflected in the shown graph, due to the evaluation logic as described in our paper.

### Live demo visualizing unfiltered data

5. Flash the ESP-side application onto two ESP-32C3's: `cd esp-side/generic-eval && idf.py flash --port /dev/ttyYOUR_FIRST_ESP_UART && idf.py flash --port /dev/ttyYOUR_SECOND_ESP_UART`
6. Run host-side live demo application: `cd host-side && python3 livedemo.py /dev/ttyYOUR_FIRST_ESP_UART /dev/ttyYOUR_SECOND_ESP_UART`

### Live demo visualizing unfiltered data on ESP32-S3 (experimental)

If you have two ESP32-S3 boards instead of ESP32-C3 boards, you can also try the above demo. For steps 2 and 4, use a separate installation of ESP IDF v6.1.1 instead of the one in `idf/`. `libopenrtt` relies on internals of the WiFi driver which can change between versions of ESP IDF.

5. Connect both ESPs via their USB Serial/JTAG ports. From `esp-side/generic-eval`, run the following once for each ESP, replacing `/dev/ttyYOUR_ESP_UART` accordingly. This way, you won't overwrite the `sdkconfig` for the ESP32-C3.

   ```sh
   idf.py -B build/s3 -DIDF_TARGET=esp32s3 -DSDKCONFIG=build/s3/sdkconfig \
       -DSDKCONFIG_DEFAULTS=sdkconfig.defaults.esp32s3 -p /dev/ttyYOUR_ESP_UART flash
   ```

6. Run the host-side live demo application just as above.

### Some notes on using `libopenrtt` on the ESP32-S3

- Register your callbacks after `esp_wifi_start()`. Before stopping WiFi, call `set_rx_cb(NULL)` and `set_tx_cb(NULL)`. Don't change callbacks from multiple tasks at once. Note that a callback might still be running when you unregister it.
- The WiFi driver calls your callbacks directly, so don't spend too much time in them. If you need the frame later on, copy it before returning.
- Leave CSI disabled, as enabling it changes the layout of the receive buffer. Use OFDM (tested at 6 Mbit/s on a 20 MHz channel).
- On the ESP32-S3, `ppTask` calls `lmacProcessTxComplete` directly, hence the use of `--wrap` when linking. Currently, the TX callback only gets called for single successful transmissions on queue 0, slot 0, and only if the frame fits in a single descriptor. The length passed to it includes the MAC header, but not the FCS.
- For TX, we use the timing correction of an FTM responder. This depends on both the width of the frame and the width of the channel. For example, sending a 20 MHz frame on a 40 MHz channel isn't the same as sending it on a 20 MHz channel. Matching FTM timestamps doesn't tell us how accurate the distances computed using other types of frames are.
- Note that the 32-bit microsecond counter wraps around after about 72 minutes.

## Description of files / folders

- `esp_side`: Flashable ESP32-C3 applications and supporting libraries.
  - `libopenrtt`: Timestamping library. Main result of our work. Name isn't final and might change in the future.
    - `include/libopenrtt.h`: API to timestamping library.
    - `include/libringbuffer.h`: Helper for passing data between `libopenrtt` callbacks and regular application code.
  - `libserial`: Helper library for more reliability when transmitting large amounts of data over emulated serial port. Only an improvement; serial communication still isn't 100% reliable. Needs `host_primitives` on host side.
  - `generic-eval`: Application meant for performing experiments. Allows for exchanging and timestamping WiFi frames in configurable circumstances, without needing to reflash the application.
  - `n-party-presence`: Implementation of proposed "Authenticated Party Presence" protocol from paper. Name might change in the future. ESP side only contains data collection and cryptography - evaluation of data and computation of final timestamps happens on host side currently, to allow for faster development. Implementation allows for more than 2 parties to participate, but that's not yet tested for accuracy.
- `host_side`: Python scripts interacting with `esp_side` apps. These scripts run on the host system, not ESPs. Currently very chaotic.
  - `data_eval`: Various helper scripts; not meant to be called directly.
  - `host_primitives.py`: Wrappers around `pyserial` to interact with ESPs over serial port. Also includes counterpart to ESP-side `libserial`.
  - `generic_data_capture.py`: Host-side counterpart for ESP-side `generic-eval`. Does one measurement burst.
  - `livedemo.py`: Live demo showing (unfiltered) measured DS-TWR distances based on our timestamps, optionally in comparison with off-the-shelf FTM. Based on `generic-eval`.
  - `random_sampling.py`, `test.py`, `twr.py`, `tuna.py`: Various scripts based on `generic-eval`. Intention of these is to help in finding optimal combination of parameters such as the size of transceived frames.
  - `n-party-presence.py`: Very chaotic script; subject to be reorganized completely. Counterpart to ESP-side `n-party-presence`. Contains evaluation logic described in the paper. Note: Party IDs, which are derived from ESP MAC addresses, are hardcoded in `esp_loop_iter` - change these to fit your hardware! Two modes of invoking: Either give it 1 or more UARTS of live ESPs, plus logfile name suffix; then it'll interactively plot various information depending on chosen configuration constants at beginning of file, as well as log all received data to logfiles for future evaluation. Or give it exactly one logfile (suffix is ignored in that case); then it'll do some statistical evaluation and put results into a `.eval` file for consumption by `n-party-presence-ugly-plotter.py`.
  - `n-party-presence-ugly-plotter.py`: Another chaotic script; subject to be reorganized. Give it 1 or more eval files from `n-party-presence.py`; then it'll plot some results and statistical evaluation according to configuration at beginning of script, and optionally also produce CSV files for external plotting (LaTeX for example).
- `openocd.sh`: Helper script for starting OpenOCD with correct arguments so that breakpoints / watchpoints work out-of-the-box. Only needed for ESP debugging.
