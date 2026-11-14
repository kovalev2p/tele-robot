#!/bin/bash
# (c) 2020 devmfc

dev_path=$(dirname /sys/bus/platform/drivers/tm16xx*/*/digits)
#echo $dev_path

start() {
	touch /run/tm16xx.run
	echo 'none' > /sys/class/leds/tm16xx\:\:power/trigger
	echo 1 > /sys/class/leds/tm16xx\:\:power/brightness
	echo 7 > $dev_path/brightness
		
	while [[ -f $dev_path/digits && -f /run/tm16xx.run ]]; do
		ip=$(ip route get 8.8.8.8 | grep -oP 'src \K[^ ]+')
		
		if [[ -e /sys/class/leds/tm16xx::usb ]]; then
			ls /sys/class/block -al|grep usb &>/dev/null \
				&& echo 1 > /sys/class/leds/tm16xx::usb/brightness \
				|| echo 0 > /sys/class/leds/tm16xx::usb/brightness
		fi 
		
		last_prt=$(echo $ip|cut -d'.' -f4);
		echo -e "\xc8$last_prt" > $dev_path/digits
		sleep 3
		
		count=4
		while [ $count -gt 0 ]
		do
			echo "$(date +"%H%M")+COLON" > $dev_path/digits
			sleep 0.5
			echo "$(date +"%H%M")-COLON" > $dev_path/digits
			sleep 0.5
			count=$(( $count - 1 ))
		done
		temp=$(cat /sys/devices/virtual/thermal/thermal_zone0/temp)
		echo "${temp:0:2}*C" > $dev_path/digits
		sleep 4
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
    start)
	   
       start
       ;;
    stop)
       stop
       ;;
    restart)
       stop
       start
       ;;
    status)
       ;;
    *)
       echo "Usage: $0 {start|stop|status|restart}"
esac

exit 0 
