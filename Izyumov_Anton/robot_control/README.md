# Robot_control

## Инструкция по подключению к raspberry pi по ssh

Делаем nmap в сети для нахождения адреса raspberry pi 192.168.0.104 выдал ip addr заменяем 104 на 0/24

```bash
sudo nmap -sn 192.168.0.0/24
```

Видим вывод

```bash
Starting Nmap 7.80 ( https://nmap.org ) at 2026-02-24 22:27 MSK
Nmap scan report for _gateway (192.168.0.1)
Host is up (0.017s latency).
MAC Address: 84:D8:1B:F1:94:9D (Tp-link Technologies)
Nmap scan report for 192.168.0.100
Host is up (0.030s latency).
MAC Address: B8:27:EB:60:2B:5D (Raspberry Pi Foundation)
Nmap scan report for 192.168.0.101
Host is up (0.034s latency).
MAC Address: 22:7F:F2:72:39:AF (Unknown)
Nmap scan report for genesis-HONOR (192.168.0.104)
Host is up.
Nmap done: 256 IP addresses (4 hosts up) scanned in 2.11 seconds
```

Именно эта часть нам и нужна, она о raspberry pi

```bash
Nmap scan report for 192.168.0.100
Host is up (0.030s latency).
MAC Address: B8:27:EB:60:2B:5D (Raspberry Pi Foundation)
```

Подключаемся к raspberry под пользователем genesis-pi (задан при загрузке ОС через RPI Imager)

```bash
ssh genesis-pi@192.168.0.100
```

Вводим пароль

```bash
56ghy
```

Видим успешное подключение

```bash
Linux genesis-pi 6.12.62+rpt-rpi-v8 #1 SMP PREEMPT Debian 1:6.12.62-1+rpt1 (2025-12-18) aarch64

The programs included with the Debian GNU/Linux system are free software;
the exact distribution terms for each program are described in the
individual files in /usr/share/doc/*/copyright.

Debian GNU/Linux comes with ABSOLUTELY NO WARRANTY, to the extent
permitted by applicable law.
```

## Передача кода сервера и запуск

Передаем необходимые файлы

```bash
scp /home/genesis/robot_control/server.cpp genesis-pi@192.168.0.102:/home/genesis-pi/
```

Компилируем код сервера

```bash
g++ -o server server.cpp -pthread
```

Запускаем код сервера

```bash
./server
```

Закрытие ssh соединения

```bash
exit
```

Выключение raspberry 

```bash
sudo shutdown -h now
```

## Работа с кодом клиента

Компиляция клиента

```bash
cd ~/robot_control/client_qt/build
make clean
qmake ~/robot_control/client_qt/src
make -j$(nproc)
```

Запуск кода клиента

```bash
cd ~/robot_control/client_qt/build
./client_qt
```

## Работа с записанным видеофайлом

Следующие команды выполняются на ПК пользователя

Передача видео с raspberry pi на ПК

```bash
scp genesis-pi@10.19.150.221:'video_raw_*.yuv' .
```

Просмотр сырого видео (без конвертации)

```bash
ffplay -f rawvideo -pixel_format yuv420p -video_size 640x480 -framerate 1 video_raw_20260902_132341.yuv
```

Конвертация видео в mp4 для воспроизведения

```bash
ffmpeg -f rawvideo -pixel_format yuv420p -video_size 640x480 -framerate 1 -i video_raw_20260902_132341.yuv -c:v libx264 -r 30 output.mp4
```

## Работа с arduino

Для загрузки кода на arduino нужно временно дать IDE доступ к порту

```bash
sudo chmod 666 /dev/ttyACM0
```

## Устарело, но пока хочу оставить

Компиляция с учетом GSTreamer (протестировано только на ноутбуке)
```bash
g++ -o server server.cpp `pkg-config --cflags --libs gstreamer-1.0` -pthread
g++ -o client client.cpp `pkg-config --cflags --libs gstreamer-1.0` -pthread
```
