Установка зависимостей:
```bash
sudo apt install libavcodec-dev libavformat-dev libavdevice-dev libavutil-dev libswscale-dev libvpx-dev libsdl2-dev
```

Запуск:
```bash
cd video_stream_module
mkdir build && cd build
cmake ..
make -j$(nproc)

./video_server
./video_client
```

Тестирование сетевых условий:
```bash
sudo apt install wondershaper
sudo tc qdisc add dev lo root tbf rate 800kbit burst 32kbit latency 400ms
sudo tc qdisc del dev lo root
```
