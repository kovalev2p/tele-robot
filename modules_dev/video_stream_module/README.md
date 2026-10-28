Установка утилит для компиляции:
```bash
sudo apt install build-essential cmake pkg-config
```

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
