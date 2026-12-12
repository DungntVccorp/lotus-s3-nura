# Thiết kế: driver sạc pin cho VNPT Lotus S3 (MT6328), chế độ server cắm USB 24/24

> **Status 2026-12-12:** charging control was dropped. On the real power source the PMIC charger cannot keep up,
> and a charging path outside its control keeps the battery at 4.35 V. The driver ships measure-only, with a
> USB-aware low-battery poweroff. See NOTES.md "Battery/charger".

Ngày: 2026-12-10. Tiếp nối việc cài Nura + kernel mainline 7.0.10 (xem `NOTES.md`).

## Mục đích

Máy sẽ chạy như một server nhỏ, **cắm USB cố định vào máy .205, 24/24**, giống chiếc iPhone đang làm việc đó.

Hiện tại kernel mainline không có driver sạc nào cho chip nguồn MT6328. Vì vậy:
- máy **không sạc khi đang cắm**: LK có bật sạc lúc khởi động, nhưng bộ hẹn giờ an toàn của bộ sạc (CHRWDT) hết hạn vì không ai gia hạn, và chip tự ngắt;
- pin sẽ cạn dần dù vẫn cắm dây.

Với máy cắm điện liên tục, điều quan trọng nhất là:
1. pin **không cạn**;
2. pin **không bị giữ ở mức đầy** suốt ngày đêm, để tránh chai và phồng.

Đo % chính xác là thứ yếu.

## Mục tiêu / Không làm / Thất bại nếu

- **Mục tiêu**
  - G1: khi cắm USB, pin được giữ trong một **dải mức** mặc định **50–70 %** (người dùng đã duyệt: dừng sạc khoảng 70 %, sạc lại khoảng 50 %).
  - G2: có `/sys/class/power_supply/` cho pin và USB: điện áp, nhiệt độ, trạng thái, % ước lượng. Hai ngưỡng dải chỉnh được lúc chạy, không cần build lại.
  - G3: sạc **tự an toàn**. Nếu kernel treo hoặc driver ngừng đo, chip tự ngắt sạc sau thời gian của CHRWDT.
  - G4: ngừng sạc khi nhiệt độ pin ngoài khoảng 0–45 °C.
- **Không làm**
  - đo % chính xác bằng fuel gauge (FGADC, coulomb counting);
  - sạc nhanh (PE+) và phân loại cổng BC1.2 (luôn coi là cổng USB máy tính);
  - suspend/wakeup;
  - sạc khi tắt máy (KPOC);
  - đưa lên upstream;
  - tách driver IIO cho ADC;
  - sửa RTC (đã có MR 15 "mt6328: add RTC support" bên mt6735-mainline, để việc sau).
- **Thất bại nếu** (kể cả khi "chạy được")
  - sạc khi chưa đọc được nhiệt độ hợp lệ;
  - còn để sạc bật khi Linux treo;
  - vượt **4.2 V** hoặc **450 mA** (trần cứng);
  - pin vẫn tụt dần khi cắm 24/24;
  - ghi vào phân vùng nào khác ngoài `boot`/`userdata`.

## Thông tin phần cứng: phân biệt đã đo và đang giả định

**Đo trên máy này** (đọc thanh ghi bằng debugfs regmap qua pwrap, ngày 2026-12-10):

| Trường | Giá trị | Ý nghĩa |
|---|---|---|
| `RGS_CHRDET` (CHR_CON0 b5) | 1 | có nguồn USB |
| `RG_CHR_EN` (CHR_CON0 b4) | 0 | bộ sạc tắt |
| `RGS_CHRWDT_OUT` (CHR_CON15 b2) | 1 | CHRWDT đã hết hạn |
| `RG_CHRWDT_EN` / `RG_CHRWDT_TD` | 1 / 3 | LK đặt; chưa rõ 3 = bao nhiêu giây |
| `RG_VBAT_CV_VTH` | 0xe | 4.2125 V theo bảng của BSP |
| `RG_CS_VTH` | 0xc | 450 mA theo bảng của BSP |
| `RG_VBAT_OV_VTH` | 0 | có thể là giá trị reset; `RGS_VBAT_OV_DET` = 1 |
| `RG_VCDT_HV_VTH` | 0xf | 10.5 V, mức trên cùng của bảng |
| `RG_BATON_EN`, `BATON_TDET_EN` | 1, 1 | |

- Các thanh ghi ADC (`AUXADC_ADC_OUT_*`) giữ giá trị **cũ, không rõ đo lúc nào**. Thanh ghi PMIC không bị xoá khi warm reset.
  - CH0 = 0x6741: nếu quy đổi ×3×1800/32768 thì ra 4356 mV. **Chưa xác minh.**
  - Kênh BATON (CH3) đang là 0.
- Địa chỉ thanh ghi trong `upmu_hw.h` của BSP khớp với `include/linux/mfd/mt6328/registers.h` của mainline. Ví dụ CHR_CON0 = 0x0f48, AUXADC_ADC0 = 0x0e00.

**Lấy từ kernel gốc 3.18 của chính máy này** (`out/stock_Image`):
- Bảng NTC loại **10 kΩ** (ở offset 0xf12a60): -20 °C → 68237 Ω … 25 °C → 10000 Ω … 60 °C → 3014 Ω.
- Bảng OCV theo DOD, 25 °C (offset 0xf13430):
  - đầy (DOD 0) là **4286 mV**: pin có trần khoảng 4.29 V, không phải loại 4.35 V;
  - 70 % ≈ 3950 mV, 50 % ≈ 3785 mV, 0 % ≈ 3400 mV.
  - Có thêm một bảng 204 điểm ở 0xf130f0.

**Giả định từ BSP tham khảo**: MT6735 generic (github SoCXin/MT6737), bản sao trong `out/ref-vendor/`. Chưa có bằng chứng các giá trị này đúng với máy này:
- điện trở kéo lên NTC 16.9 kΩ lên 1.8 V (chỉ đúng khi dùng NTC 10k, mà điều này đã xác nhận);
- R_SENSE 68 mΩ;
- bảng `CS_VTH` (dòng) và `VBAT_CV_VTH` (áp); bảng `VCDT_HV_VTH`;
- công thức ADC: CH0/CH1 ×3×1800/32768; CH2..CH6 ×1800/4096;
- thứ tự kênh: 0 BATSNS, 1 ISENSE, 2 VCDT, 3 BATON, 4 nhiệt độ PMIC;
- bảng thời gian `CHRWDT_TD`: mã nguồn chỉ ghi giá trị 0 = 4 s.

**Không giá trị giả định nào được phép quyết định việc bật sạc** cho đến khi Pha 1 xác nhận nó trên máy.

## Các cách đã cân nhắc

- **A. Một driver gọn trong kernel, chính sách sạc kiểu server.** Người dùng **đã chọn**.
  - Lý do chọn: chỉ có một chỗ, khó hỏng, và tự an toàn nhờ CHRWDT.
- **B. Driver kernel mỏng, chính sách nằm trong dịch vụ userspace.** Không chọn.
  - Hai phần phải giữ khớp nhau; dịch vụ chết thì ngừng sạc và pin cạn.
- **C. Port nguyên bộ battery của MediaTek** (battery_common, linear_charging, battery_meter). Không chọn.
  - Viết cho API 3.18, rất lớn; độ chính xác % không đáng công với server.
- Đã kiểm tra GitLab mt6735-mainline: các nhánh và MR **không có** driver sạc hay AUXADC nào cho MT6328.

## Thiết kế

### Vị trí trong kernel (gói `linux-postmarketos-mediatek-mt6735`, nhánh pmaports `vnpt-lotuss3`)

- Patch MFD: thêm cell `mt6328-charger` (of_compatible `mediatek,mt6328-charger`) vào `mt6328_devs[]` trong `drivers/mfd/mt6397-core.c`.
- Patch driver mới `drivers/power/supply/mt6328-charger.c`, Kconfig `CHARGER_MT6328`, bật `=y`.
  - Driver dùng regmap của pwrap qua MFD cha. Regmap này không có cache, nên mỗi lần đọc là đọc thật.
  - Phần đọc ADC nằm luôn trong driver, theo trình tự của `pmic_auxadc.c`:
    1. bật `AUXADC_CK_AON`, `RG_VBUF_EN`, `RG_CLKSQ_EN_AUX_AP_MODE`;
    2. ghi `AUXADC_RQST0_SET` = (1 << kênh);
    3. chờ bit RDY (có timeout);
    4. lấy 15 hoặc 12 bit.
- Sửa DTS (patch 0001): thêm node `charger { compatible = "mediatek,mt6328-charger"; }` dưới `pmic`, kèm ngưỡng mặc định nếu builder thấy hợp lý.

### Vòng điều khiển (delayed work, chu kỳ khoảng 10 s)

Mỗi vòng làm theo thứ tự:

1. **Đo**:
   - VBAT: CH0, lấy trung bình vài mẫu;
   - nhiệt độ pin: CH3, đổi từ áp sang điện trở rồi sang °C bằng bảng NTC 10k;
   - VCDT: CH2;
   - `RGS_CHRDET`;
   - `RGS_BATON_UNDET`: pin có được gắn không.
2. **Kiểm tra hợp lệ (fail closed)**: nếu một trong các điều kiện sau xảy ra thì **tắt sạc, không gia hạn CHRWDT**, và ghi log:
   - đọc ADC bị timeout;
   - VBAT ngoài 3000–4400 mV;
   - nhiệt độ ngoài -20..70 °C (vượt bảng hoặc hở mạch NTC);
   - không thấy pin;
   - VCDT cao bất thường.
3. **Quyết định**, theo dải mức:
   - đổi ngưỡng % sang mV bằng bảng OCV của máy;
   - nếu đang sạc và VBAT ≥ mV(end), mặc định khoảng 3950 mV, thì **dừng sạc**;
   - nếu đang nghỉ và VBAT ≤ mV(start), mặc định khoảng 3785 mV, thì **sạc**.
   - Đo VBAT lúc đang sạc sẽ cao hơn OCV, nên ngưỡng dừng tác động sớm hơn một chút. Như thế là thận trọng, chấp nhận được.
   - Ngoài khoảng 0–45 °C thì không sạc, có trễ khoảng 3 °C.
   - Rút USB (`CHRDET` = 0) thì chuyển sang trạng thái nghỉ.
4. **Thực thi**:
   - Bật sạc theo trình tự `charging_enable()` của BSP: các bit CSDAC, `CS_EN`, `HWCV_EN`, `VBAT_CV_EN`, `CHR_EN`.
   - Tắt sạc theo nhánh disable của cùng hàm.
   - Xoá cờ `CHRWDT_OUT` bằng trình tự `charging_reset_watch_dog_timer()`, gồm `CHRWDT_WR` và `CHRWDT_FLAG_WR`.
5. **Gia hạn CHRWDT** **chỉ khi** vòng này đã đo được giá trị mới và hợp lệ, **và** đang ở trạng thái sạc. Không có bộ hẹn giờ gia hạn chạy riêng.
   - `CHRWDT_TD` chọn sao cho thời gian hết hạn bằng khoảng 3–4 chu kỳ vòng điều khiển. Giá trị cụ thể được đo ở Pha 2.

### Giới hạn phần cứng, đặt rõ lúc probe, không kế thừa từ LK

- **Dòng sạc** `CS_VTH` mặc định = **200 mA**. Trần cứng trong code là 450 mA, vì cổng USB 2.0 chỉ cấp 500 mA.
- **Áp CV** đặt khoảng 100 mV trên mV(end), làm chốt chặn phần cứng phía sau ngưỡng của phần mềm. Trần cứng trong code là **4.2 V**.
- **Ngưỡng quá áp** `VBAT_OV_VTH` = 4.3 V (giá trị 2 theo BSP), bật `VBAT_OV_EN`.
- **Ngưỡng điện áp sạc cao** `VCDT_HV_VTH` = 6.5 V, bật `VCDT_HV_EN`.
- Mọi giá trị ghi từ sysfs đều bị kẹp trong các trần trên. Bảng của chip cho phép tới 4.44 V và 2 A, nên phải kẹp trong code.
- Khi `remove` hoặc `shutdown`: tắt sạc. Lúc khởi động lại, LK tạm quản lý như hiện nay.

### Giao diện cho người dùng

- `power_supply` loại BATTERY, tên `battery`:
  - `status` (Charging / Not charging / Discharging);
  - `present`, `health` (Good / Overheat / Cold / …);
  - `voltage_now`, `temp`;
  - `capacity`: % ước lượng từ bảng OCV, chỉ để tham khảo;
  - `charge_control_start_threshold` và `charge_control_end_threshold`: ghi được, đơn vị %, mặc định 50/70;
  - `constant_charge_current`: ghi được, kẹp ≤ 450 mA, mặc định 200 mA;
  - `constant_charge_voltage`: chỉ đọc;
  - `current_now` (tuỳ chọn): tính từ (ISENSE − BATSNS) / R_SENSE, chỉ bật nếu Pha 1 thấy hợp lý.
- `power_supply` loại USB, tên `usb`: `online` (lấy từ CHRDET), `voltage_now` (lấy từ VCDT).
- Mỗi lần đổi trạng thái thì ghi một dòng `dev_info`.
- Ngưỡng đặt qua sysfs mất khi khởi động lại. Muốn giữ thì người dùng thêm một dòng vào `/etc/local.d`; việc này được ghi vào NOTES.

### Các pha triển khai và kiểm thử

Cài kernel bằng cách:
- build bằng pmbootstrap;
- chép `boot.img` sang máy qua SSH;
- `dd` vào `mmcblk0p7`, sau khi kiểm tra `PARTNAME` = boot và so sha256.

Nếu kernel mới hỏng: vào Fastboot, `fastboot flash boot out/boot-nura.img`.

- **Pha 1: không ghi thanh ghi sạc.**
  - Driver chỉ ghi các thanh ghi bật xung nhịp và yêu cầu đo của ADC; bật sạc bị khoá bằng một cờ.
  - Xác nhận:
    - VBAT hợp lý và nhất quán với bảng OCV; có máy đo thì so thêm;
    - VCDT khoảng 5 V khi cắm và giảm khi rút (nếu rút được qua mạng thì đã rút);
    - nhiệt độ gần nhiệt độ phòng, và tăng khi máy chạy tải;
    - `CHRDET` đổi theo cắm/rút.
  - Xác định lại con số 4356 mV.
  - **Cổng:** chỉ sang Pha 2 khi cả VBAT và nhiệt độ đều đáng tin.
- **Pha 2: bật sạc.**
  - Kiểm tra:
    - VBAT tăng khi đang sạc;
    - nếu có `current_now` thì dòng > 0 và ≤ mức đã đặt (200 mA);
    - sạc dừng đúng ngưỡng end và tiếp tục đúng ngưỡng start (có thể tạm đặt dải hẹp để quan sát nhanh).
  - **Thử fail-safe**: một nút debug dừng việc gia hạn CHRWDT, xác nhận `CHR_EN` về 0 trong thời gian TD. Đây cũng là cách đo bảng TD.
- **Pha 3: chạy thử 24 giờ** (cắm Mac, sau đó cắm .205).
  - Đạt khi:
    - VBAT không có xu hướng giảm qua 24 giờ dưới tải thật. Lưu ý với bộ sạc tuyến tính, tải hệ thống lấy điện ở nút pin, nên dòng bị giới hạn có thể không đủ;
    - đếm số lần chuyển sạc ↔ nghỉ mỗi ngày;
    - nhiệt độ pin cao nhất < 45 °C.
  - Ghi kết quả vào ledger và NOTES.

## Tải dự kiến (người dùng trả lời, 2026-12-10)

- Máy chạy vài service nhỏ, không build. Tải thỉnh thoảng mới cao, không cao liên tục.
- Vì vậy **dòng sạc mặc định là 200 mA** (người dùng chốt; chip không có mức 100 mA, các mức gần nhất là 70 và 200).
  Dòng này chỉnh được qua sysfs, nhưng không vượt trần cứng 450 mA. Không giới hạn CPU.
- Máy sẽ cắm vào **cổng 1 của máy .205** (giống iPhone).
- Nếu Pha 3 thấy pin tụt dần, thì khi đó mới xét lại (hỏi người dùng về cổng USB của .205).

## Quyết định bổ sung sau khi soát (của Claude, người dùng có thể sửa)

- **Kiểm tra lúc rút/cắm cáp:** người dùng là người rút và cắm lại (họ đã làm vậy trước đây). Nếu không có đồng hồ vạn năng, VBAT được đối chiếu với bảng OCV của máy.

- **Ai xác nhận một pha đã đạt:** Claude, dựa trên số đo. Trước khi bật sạc lần đầu (chuyển từ Pha 1 sang Pha 2), Claude báo số liệu cho người dùng.
- **Ghi log lâu dài:** mỗi phút ghi một dòng vào `/var/log/battery.csv`, gồm thời gian, VBAT, nhiệt độ, VCDT, trạng thái và `CHRDET`. Dùng một dịch vụ OpenRC nhỏ đọc sysfs. Nhờ đó, phép thử rút cáp (lúc đó mất SSH) và lần chạy 24 giờ đọc lại được sau.
- **Khi fail-closed kéo dài:**
  - Driver báo `health` = Unspecified failure hoặc Overheat/Cold, và ghi `dev_warn` mỗi phút.
  - Khi VBAT ≤ 3450 mV (gần 0 % theo bảng OCV): gọi `orderly_poweroff()` để tắt máy sạch, tránh hỏng ext4.
  - Sau khi cạn pin, máy có tự lên lại khi còn cắm USB hay không thì phụ thuộc LK, và được **quan sát**, không thiết kế.
- **Kernel treo:** không nằm trong phạm vi này. Việc dùng `mtk-wdt` để tự reboot được ghi ở NOTES như một việc riêng cho sau.

## Phần để builder tự quyết

- Chu kỳ vòng điều khiển và số mẫu ADC lấy trung bình.
- Ngưỡng thì đặt bằng thuộc tính DT hay hằng trong code.
- Cơ chế khoá sạc ở Pha 1: module param, thuộc tính DT hay Kconfig.
- Nút debug để thử fail-safe nằm ở debugfs hay module param.
- Cách nội suy bảng OCV và bảng NTC.
- Có làm `current_now` hay không.
