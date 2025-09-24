我家智慧電表上傳至Nax
mariadb

CPM-12D電表通訊<br>
ADD(位址)			002Ah   1<br>
BAUDE(刨率)			002Bh	9600<br>
PARI(同位檢查)			002Ch	N.8.2<br>
Voltage(平均電壓)		0137h	(Hight Word)	0138h	(Low word)<br>
Current(平均電流)		0147h	(hight word)	0148h	(low word)<br>
pf(平均功率因數)		0166h
watt(有效功率)			0151h	(hight word)	0152h	(low word)<br>
total_watt_hours(千瓦小時)	0185h	(hight word)	0186h	(low word)<br>
-------------------------------------------------------------------------------<br>
功能每5分鐘上傳一次數據，睡眠5分鐘醒來5分鐘<br>
有OTA線上更新任體功能