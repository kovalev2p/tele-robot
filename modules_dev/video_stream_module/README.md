Установка утилит для компиляции:
```bash
sudo apt install build-essential cmake pkg-config
```

Установка зависимостей:  
полная:
```bash
sudo apt install libavcodec-dev libavformat-dev libavdevice-dev libavutil-dev libswscale-dev libvpx-dev libsdl2-dev
```
для сервера (без SDL2):
```bash
sudo apt install libavcodec-dev libavformat-dev libavdevice-dev libavutil-dev libswscale-dev libvpx-dev
```

Комиляция и флаги:

клиент + сервер
```bash
cd video_stream_module
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_LIBX264=OFF ..
make -j$(nproc)
```

только сервер:
```bash
cd video_stream_module
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release -DBUILD_CLIENT=OFF -DENABLE_LIBX264=OFF ..
make -j$(nproc)
```

только клиент:
```bash
cd video_stream_module
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_LIBX264=OFF ..
make -j$(nproc) video_client
```

без доп. флагов:
```bash
cd video_stream_module
mkdir build && cd build
cmake ..
make -j$(nproc)
```

Запуск:
```bash
./video_server
./video_client
```

Если что-то не так: `rm -rf build` и собрать заново.

Флаг `ENABLE_LIBX264`:  
```sh
cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_LIBX264=ON ..
```
При сборке с флагом `-DENABLE_LIBX264=ON` собирается версия для тестирования H264. Поскольку для неё используется GPL-библиотека libx264, бинарники, собранные с этим флагом **нельзя распространять** — они используются только для локального тестирования. При работе на Amlogic используйте версию без этого флага: она автоматически использует аппаратный кодек.

Тестирование сетевых условий:
```bash
sudo apt install wondershaper
sudo tc qdisc add dev lo root tbf rate 800kbit burst 32kbit latency 400ms
# or with bigger burst for 720p
sudo tc qdisc add dev lo root tbf rate 1500kbit burst 200kbit latency 100ms
# or
sudo tc qdisc add dev lo root tbf rate 500kbit burst 200kbit latency 100ms
# remove:
sudo tc qdisc del dev lo root
```

Подстройка FPS камеры:  
Программа должна подстроиться под камеру автоматически, но в качестве дефолтного варианта (который будет проверяться первым) рассматривается 720p@30fps MJPEG.  
Для уменьшения задержки запуска и увеличения FPS можно изменить парамерты в `include/server/capture.hpp` в соответсиви с параметрами камеры:
```sh
v4l2-ctl -d /dev/video0 --list-formats-ext
```

Проверка наличия кодека vp9:
```bash
sudo apt install ffmpeg
ffmpeg -encoders 2>/dev/null | grep vp9
```

Ожидаемая строка: `V....D libvpx-vp9 libvpx VP9 (codec vp9)`.  
При запуске сервера без кодека выведется `VP9 encoder not found`.

Информация о заимствованных программах и их авторских правах доступна в [[NOTICE.md]].
