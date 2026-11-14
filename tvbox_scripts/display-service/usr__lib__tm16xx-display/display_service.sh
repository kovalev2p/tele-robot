#!/bin/bash
# (c) 2020 devmfc
# modified

dev_path=$(dirname /sys/bus/platform/drivers/tm16xx*/*/digits)

start() {
    touch /run/tm16xx.run
    echo 'none' > /sys/class/leds/tm16xx\:\:power/trigger
    echo 1    > /sys/class/leds/tm16xx\:\:power/brightness
    echo 7    > $dev_path/brightness

    while [[ -f $dev_path/digits && -f /run/tm16xx.run ]]; do
        ip=$(ip route get 8.8.8.8 2>/dev/null | grep -oP 'src \K[^ ]+')

        if [[ -e /sys/class/leds/tm16xx::usb ]]; then
            ls /sys/class/block -al | grep usb &>/dev/null \
                && echo 1 > /sys/class/leds/tm16xx::usb/brightness \
                || echo 0 > /sys/class/leds/tm16xx::usb/brightness
        fi

        # 1. clock
        echo "$(date +"%H%M")+COLON" > $dev_path/digits
        sleep 1

        # 2. temp
        temp=$(cat /sys/devices/virtual/thermal/thermal_zone0/temp)
        echo "${temp:0:2}*C-COLON" > $dev_path/digits
        sleep 1

        # 3. "IP:  "
        echo "1P+COLON" > $dev_path/digits
        sleep 1

        # 4. IP
        if [[ -n "$ip" ]]; then
            echo "$(echo $ip | cut -d'.' -f1)-COLON" > $dev_path/digits; sleep 1
            echo "$(echo $ip | cut -d'.' -f2)-COLON" > $dev_path/digits; sleep 1
            echo "$(echo $ip | cut -d'.' -f3)-COLON" > $dev_path/digits; sleep 1
            echo "$(echo $ip | cut -d'.' -f4)-COLON" > $dev_path/digits; sleep 1

			# empty with colon
			echo "    " > $dev_path/digits
            echo "+COLON" > $dev_path/digits
            sleep 0.5
        else
            echo "    " > $dev_path/digits
            echo "+COLON" > $dev_path/digits;
            sleep 1
        fi
    done
    echo '' > $dev_path/digits
    echo "stop"
}

stop() {
    echo stopping...
    rm -f /run/tm16xx.run
    sleep 0.2
    echo 0 > $dev_path/brightness
}

case "$1" in
    start)   start ;;
    stop)    stop ;;
    restart) stop; start ;;
    status)  ;;
    *)       echo "Usage: $0 {start|stop|status|restart}" ;;
esac

exit 0
