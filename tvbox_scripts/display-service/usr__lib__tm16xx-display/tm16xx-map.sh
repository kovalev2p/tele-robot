#!/bin/bash
dev_path=$(dirname /sys/bus/platform/drivers/tm16xx/*/digits)
sleep_sec=2
echo $dev_path

if [ ! -d $dev_path ]; then
	echo "Could not find Segmented Led Display device.. exit"
	exit 2
fi


# segment to memory bit mapping 

# common anode 8 segments / 5 digits (x88prox3, tox1) fd6551 dat: GPIOA_14 clk: GPIOA_15
map1=(#  a  b  c  d  e  f  g  h
		00 01 02 03 04 05 06 ff	#DIG1  byte idx<4|bit idx
		10 11 12 13 14 15 16 ff	#DIG2
		20 21 22 23 24 25 26 ff	#DIG3
		30 31 32 33 34 35 36 ff	#DIG4
		45 40 41 ff 46 ff ff ff	#ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
		44 42 43 ff ff 45 ff ff	#ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)

# common anode 8 segments / 5 digits REVERSE (h96maxx3, hk1x3) fd6551
map2=(#  a  b  c  d  e  f  g  h
		40 41 42 43 44 45 46 ff	#DIG1  byte idx<4|bit idx
		30 31 32 33 34 35 36 ff	#DIG2
		20 21 22 23 24 25 26 ff	#DIG3
		10 11 12 13 14 15 16 ff	#DIG4
		00 05 06 ff 01 ff ff ff	#ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
		04 03 02 ff ff ff ff ff	#ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)

# common anode 8 segments / 4 digits REVERSE UPSIDE DOWN (tanixtx3) fd650 dat:GPIOA_14 clk:GPIOA_15
map3=(#  a  b  c  d  e  f  g  h
		33 34 35 30 31 32 36 ff	#DIG1  byte idx<4|bit idx
		23 24 25 20 21 22 26 ff	#DIG2
		13 14 15 10 11 12 16 ff	#DIG3
		03 04 05 00 01 02 06 ff	#DIG4
		ff ff ff ff ff ff ff ff	#ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
		ff ff ff ff ff ff ff ff	#ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)

# common anode > 8 segments (a95xf2)
map4=(#  a  b  c  d  e  f  g  h
        00 01 02 03 04 05 06 ff #DIG1  byte idx<4|bit idx
        20 21 22 23 24 25 26 ff #DIG2
        40 41 42 43 44 45 46 ff #DIG3
        60 61 62 63 64 65 66 ff #DIG4
        82 83 86 85 ff ff ff ff #ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
        84 ff ff ff ff ff ff ff #ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)

# common cathode > 8 segments (x96air/x96maxplus) tm1628
map5=(#  a  b  c  d  e  f  g  h
        07 27 47 67 87 a7 c7 ff #DIG1  byte idx<4|bit idx
        06 26 46 66 86 a6 c6 ff #DIG2
        05 25 45 65 85 a5 c5 ff #DIG3
        04 24 44 64 84 a4 c4 ff #DIG4
        23 03 ff ff 43 63 a3 c3 #ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
        83 ff ff 03 23 ff ff ff #ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)

# common anode 8 segments / 5 digits  (T95 Plus) REVERSE fd6551
map6=(#  a  b  c  d  e  f  g  h
		13 14 15 10 11 12 16 ff	#DIG4
		23 24 25 20 21 22 26 ff	#DIG3
		33 34 35 30 31 32 36 ff	#DIG2
		43 44 45 40 41 42 46 ff	#DIG1  byte idx<4|bit idx
		ff 05 06 ff ff ff ff ff	#ICO0-7 : POWER LAN WLAN BT USB SD HDMI CVBS
		01 02 03 ff ff ff ff ff	#ICO8-15: COLON PLAY PAUSE APPS SETUP RESV1 RESV2 RESV3
)



echo ${map6[@]} > $dev_path/mapping
echo 7 > $dev_path/brightness

#echo '+POWER+ETH+WIFI+BT+USB+CARD+HDMI+CVBS+COLON+PLAY+PAUSE+APPS+SETUP' > $dev_path/digits

echo 3333+PAUSE > $dev_path/digits
#echo -COLON-LAN-WLAN-PAUSE > $dev_path/digits

echo ok
exit
echo POWER:
echo +POWER > $dev_path/digits
sleep $sleep_sec
echo -POWER > $dev_path/digits
sleep $sleep_sec
echo LAN:
echo +LAN  > $dev_path/digits
sleep $sleep_sec
echo WLAN: 
echo +WLAN  > $dev_path/digits
sleep $sleep_sec
echo BT:  
echo +BT  > $dev_path/digits
sleep $sleep_sec
echo USB: 
echo +USB  > $dev_path/digits
sleep $sleep_sec
echo SD: 
echo +SD  > $dev_path/digits
sleep $sleep_sec
echo HDMI: 
echo +HDMI > $dev_path/digits
sleep $sleep_sec
echo CVBS: 
echo +CVBS > $dev_path/digits
sleep $sleep_sec
echo COLON: 
echo +COLON > $dev_path/digits
sleep $sleep_sec
echo -COLON > $dev_path/digits


