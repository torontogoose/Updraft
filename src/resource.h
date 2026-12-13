/* Updraft - resource and control IDs */
#ifndef CL_RESOURCE_H
#define CL_RESOURCE_H

#define CL_APP_NAME      L"Updraft"
#define CL_APP_VERSION   L"1.2.0"
#define CL_VER_NUM       1,2,0,0
#define CL_VER_STR       "1.2.0.0"

#define IDI_APP          101
#define IDI_TRAY_ON      102
#define IDI_TRAY_OFF     103
#define IDR_PAWN_INTEL   201
#define IDR_PAWN_AMD17   202

/* settings window controls */
#define IDC_STATUS1      1001
#define IDC_STATUS2      1002
#define IDC_GRP_FAN      1010
#define IDC_MODE_LOW     1011
#define IDC_MODE_MED     1012
#define IDC_MODE_HIGH    1013
#define IDC_MODE_MANUAL  1014
#define IDC_MODE_CURVE   1015
#define IDC_MAN_LABEL    1020
#define IDC_MAN_SLIDER   1021
#define IDC_MAN_VALUE    1022
#define IDC_MAN_DIAL     1023
#define IDC_SENSOR_LABEL 1030
#define IDC_SENSOR       1031
#define IDC_HYST         1032
#define IDC_CURVE        1040
#define IDC_PRESET_LOW   1041
#define IDC_PRESET_MED   1042
#define IDC_PRESET_HIGH  1043
#define IDC_CURVE_HINT   1044
#define IDC_PRESET_LABEL 1045
#define IDC_GRP_LIGHT    1050
#define IDC_LIGHT_ON     1051
#define IDC_EFFECT_LABEL 1052
#define IDC_EFFECT       1053
#define IDC_COLOR_LABEL  1054
#define IDC_COLOR        1055
#define IDC_BRIGHT_LABEL 1056
#define IDC_BRIGHT       1057
#define IDC_LSPEED_LABEL 1058
#define IDC_LSPEED       1059
#define IDC_GRP_OPT      1070
#define IDC_POWER        1071
#define IDC_AUTOSTART    1072
#define IDC_OFF_SLEEP    1073
#define IDC_DIAG         1074
#define IDC_ADMIN        1075
#define IDC_GETSENSOR    1076

/* diagnostics window */
#define IDC_DIAG_TEXT    1101
#define IDC_DIAG_RESCAN  1102
#define IDC_DIAG_FORGET  1103
#define IDC_DIAG_INFO    1104
#define IDC_DIAG_CAL     1105
#define IDC_DIAG_COPY    1106

/* tray menu */
#define IDM_OPEN         2001
#define IDM_MODE_BASE    2010 /* + CL_MODE_* */
#define IDM_LIGHTS       2020
#define IDM_POWER        2021
#define IDM_EXIT         2030

#endif
