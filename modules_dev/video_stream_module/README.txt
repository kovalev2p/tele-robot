Для установки зависимостей:
sudo apt install libavcodec-dev libavformat-dev libavdevice-dev libavutil-dev libswscale-dev libvpx-dev libsdl2-dev

Запуск:
```
cd video_stream_module
mkdir build && cd build
cmake ..
make -j$(nproc)

./video_server
./video_client
```
