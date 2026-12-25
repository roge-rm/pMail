#define MainForm 1000

/* The list, view and labels on MainForm (mailview.c) */
#define BtnGetMail 1020
#define BtnNew 1021
#define BtnLabels 1022
#define BtnDone 1023
#define BtnReply 1024
#define BtnPrev 1025
#define BtnNext 1026
#define BtnLblOpen 1027
#define BtnLblCancel 1028
#define BtnScrUp 1029
#define BtnScrDown 1030
/* Action buttons (Preferences): icons for Archive, Delete and a Reply pop-up, and the
   list's New and Labels and the view's arrows where they sit with them */
#define BtnMsgArchive 1031
#define BtnMsgDelete 1032
#define BtnReplyPop 1033
#define LstReplyPop 1034
#define BtnNewA 1035
#define BtnLabelsA 1036
#define BtnPrevA 1037
#define BtnNextA 1038
/* The actions popped up by holding the pen on a list row (mailkeys.c) */
#define LstRowPop 1039
#define MainMenu 1200
#define MnNew 1201
#define MnReply 1202
#define MnReplyAll 1203
#define MnForward 1204
#define MnArchive 1205
#define MnDelete 1206
#define MnRead 1207
#define MnUnread 1208
#define MnGetMail 1210
#define MnLabels 1211
#define MnNextAcct 1212
#define MnPrevAcct 1213
#define MnSettings 1220
#define MnAbout 1221
#define MnKeys 1222
#define MnPrefs 1223
#define MnLoadRest 1224
#define MnLabel 1225
#define MnDraft 1226
#define MnPrevMsg 1227
#define MnNextMsg 1228
#define MnInbox 1229
#define MnSent 1230
#define MnAllMail 1231
#define MnRefresh 1232
#define LabelsForm 1320
#define LstLabels 1321
#define AboutForm 1300
#define BtnAboutOk 1301
#define LblAboutVersion 1302
#define KeysForm 1310
#define BtnKeysOk 1311
#define ComposeForm 1001
#define FldTo 1010
#define FldCc 1011
#define FldSubject 1012
#define FldBody 1013
/* Along the bottom of ComposeForm and the draft question, OS 5 only */
#define BtnSend 1014
#define BtnCmpCancel 1015
#define BtnCmpSave 1016
#define DraftAlert 1910

/* Setup and settings forms (setup.c) */
#define ListForm 1100
#define LstAccounts 1101
#define BtnListDone 1102
#define BtnListNew 1103
#define BtnListEdit 1104

#define IntroForm 1110
#define BtnIntroNext 1111
#define BtnIntroCancel 1112
#define TrgSvcIntro 1113
#define LstSvcIntro 1114

#define AccountForm 1120
#define FldAddr 1121
#define FldPass 1122
#define TrgVia 1123
#define LstVia 1124
#define FldPid 1125
#define FldPkey 1126
#define TrgFs 1127
#define LstFs 1128
#define PbBody0 1130
#define PbBody1 1131
#define PbBody2 1132
#define PbBody3 1133
#define PbCache0 1134
#define PbCache1 1135
#define PbCache2 1136
#define BtnClear 1137
#define BtnSave 1138
#define BtnCancel 1139
#define BtnDelete 1140
#define BtnServers 1141
#define TrgSvc 1142
#define LstSvc 1143
#define FldAImapHost 1144
#define FldAImapPort 1145
#define FldASmtpHost 1146
#define FldASmtpPort 1147
#define FldName 1148
#define GrpBody 1
#define GrpCache 2

#define ServersForm 1150
#define FldImapHost 1151
#define FldImapPort 1152
#define FldSmtpHost 1153
#define FldSmtpPort 1154
#define FldHelpHost 1155
#define FldHelpPort 1156
#define BtnSrvDone 1157
#define FldSig 1158

#define FailForm 1170
#define FldFailText 1171
#define BtnFailOk 1172

#define DeleteForm 1180
#define FldDelText 1181
#define BtnDelYes 1182
#define BtnDelNo 1183

/* Options > Preferences (prefs.c) */
#define PrefsForm 1500
#define TrgPrRows 1501   /* OS 5 only */
#define LstPrRows 1502
#define TrgPrCheck 1503
#define LstPrCheck 1504
#define ChkPrLaunch 1505
#define ChkPrRead 1506
#define ChkPrConfirm 1507
#define TrgPrFont 1508
#define LstPrFont 1509
#define BtnPrPass 1510
#define BtnPrRemove 1511
#define TrgPrIdle 1512
#define LstPrIdle 1513
#define ChkPrCache 1514
#define BtnPrOk 1515
#define BtnPrCancel 1516

/* Command toolbar icons (mailkeys.c), from art/icon-cmd-*.txt */
#define BmpCmdReply 1400
#define BmpCmdReplyAll 1401
#define BmpCmdForward 1402
#define BmpCmdArchive 1403
#define BmpCmdLabel 1404

/* Action button icons on MainForm, from art/icon-btn-*.txt; on the Dana framed, with a pressed look */
#define BmpBtnArchive 1430
#define BmpBtnDelete 1431
#define BmpBtnReply 1432
#define BmpBtnArchiveOn 1433
#define BmpBtnDeleteOn 1434
#define BmpBtnReplyOn 1435

/* Action buttons check box on PrefsForm (prefs.c) */
#define ChkPrAction 1517
/* Keep a log check box on PrefsForm (prefs.c) */
#define ChkPrLog 1518

/* Confirm before delete: an alert on OS 5, a form with keys on the Dana (mailkeys.c) */
#define DelMsgAlert 1920
#define DelMsgForm 1520
#define FldDelMsgText 1521
#define BtnDelMsgYes 1522
#define BtnDelMsgNo 1523

/* The app lock (lock.c) */
#define LockForm 1400
#define FldPass1 1401
#define FldPass2 1402
#define FldPass3 1403
#define BtnLockOk 1404
#define BtnLockAgain 1405
#define PassForm 1410
#define BtnPassOk 1414
#define BtnPassCancel 1415
#define ConfirmForm 1420
#define FldConfText 1421
#define BtnConfYes 1422
#define BtnConfNo 1423

/* The OS 5 build started on a device without Palm OS 5 (main.c) */
#define NeedOS5Alert 1900
#define NeedDanaAlert 1901
#define NeedOS35Alert 1902
#define NeedPalmAlert 1903
#define NeedMemAlert 1904
