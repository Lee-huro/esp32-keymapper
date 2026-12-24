// 固件版本：年月日＋當天第幾版（2 位）。每次要發佈的固件都要加大；S3-B 和 P4 用同一個檔案、各自編譯。
// 經 USB（PING 回覆，給 APP）和 COM 口（#KM 狀態行，給 Windows 程式）回報，兩邊用它判斷要不要更新。
// 固件檔裡留一個 "KMFW=版本" 的字串，tools/app_release.py 從固件庫的檔案讀出來寫進 update.json。
#pragma once
// 這份固件至少要哪一版 APP（versionCode）才認得，比它舊的 APP 會找不到板子。不寫進固件，只給 app_release.py 用。0 = 都可以
#define FW_APP_MIN 47      // 2.9.6：認得輪換的 USB 編號
#define FW_BUILD 2026122405
#define FW_STR_(x) #x
#define FW_STR(x) FW_STR_(x)
#define FW_TAG "KMFW=" FW_STR(FW_BUILD)
