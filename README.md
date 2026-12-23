# Marble Madness
A Digital Marble Roller maker project.

## Configure WiFi settings

When Marble Madness boots, it tries the saved WiFi network for 20 seconds. If there is none or it can't connect, it starts a captive portal on its own open access point, **MarbleMadnessAP**.

Join that network with your phone or laptop and follow the setup page (http://4.3.2.1/ if it doesn't open by itself). Marble Madness restarts with the new settings.

If a saved network can't be reached, the portal restarts the device after 3 minutes to try it again.

To open the setup page even when the saved network works, reset the device twice within 10 seconds. The saved settings are kept until you enter new ones; reset once to go back to them.

To erase the saved WiFi settings, open http://MarbleMadness/clear.

## REST API documentation

Marble Madness connects to the WiFi with the device name "MarbleMadness." The web ui and REST API can be found at http://MarbleMadness/. 
Alternately, check your router for the IP address.

There are four REST endpoints that make up the REST API:

1. "http://MarbleMadness/api/settings"
1. "http://MarbleMadness/api/modes"
1. "http://MarbleMadness/api/faces"

## 'Settings' REST API

A GET sent to the Settings endpoint will return a result that includes the following entries:
PUT will allow you to set some or all of the same values.

```
{
    "mode": "MarbleMadness",
    "brightness": 255,
    "speed": 25,
    "clockFace": "Off",
    "clockColor": "#FFFFFF"
}
```

### Mode

The mode specifies which of the available MarbleMadness modes is currently active. This can vary as more are added or removed. "Random" shows one of the other modes, changing every 60 seconds, using that mode's own speed and brightness.

Currently the list of available modes includes:

```
{
    "Random",
    "MarbleRoller",
    "xy_test",
    "test",
    "off"
}    
```        

### Brightness

The valid range is 0 (off) to 255 (bright). The default is 255.

### Speed

Speed is a value between 0 (slow) to 255 (fast). The default is 127.
Not all modes can honor all speeds; each one is responsible for making a 'best effort.'

### clockFace

Choose what clock face (if any) is displayed.

```
{
    "Off",
    "Digital",
    "Analog"
}
```

### clockColor

A hexadecimal color is specified with: #RRGGBB, where the RR (red), GG (green) and BB (blue) hexadecimal integers specify the components of the color.

## 'Modes' REST API

A GET sent to the /api/modes endpoint will return an array of the available modes.
PUT will allow you to set some or all of the same values.

A sample result would be the following:

```
["MarbleRoller","xy_test","test"]
```

## 'Faces' REST API

A GET sent to the /api/faces endpoint will return an array of the available clock faces.
PUT will allow you to set some or all of the same values.

A sample result would be the following:

```
["Off","Digital","Analog"]
```
