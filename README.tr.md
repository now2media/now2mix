[🇬🇧 English Documentation](README.md) | 🇹🇷 **Türkçe**

<div align="center">
  <img src="logo-mix.png" alt="now2mix" width="220"/>
  <h3>Açık Kaynak Canlı Yayın Mikseri (Switcher), Çok Katmanlı Kompozitör, 16 Kanal Ses Konsolu, Kayıt ve Çoklu Akış (Stream)</h3>
  <p>
    <a href="LICENSE"><img src="https://img.shields.io/badge/Lisans-GPLv3-blue.svg" alt="Lisans: GPLv3"/></a>
    <img src="https://img.shields.io/badge/Platform-Linux%20x64%20%7C%20Windows%20x64%20%7C%20macOS-lightgrey.svg" alt="Platform: Linux x64 | Windows x64 | macOS"/>
    <img src="https://img.shields.io/badge/Motor-now2sdk-orange.svg" alt="Motor: now2sdk"/>
    <img src="https://img.shields.io/badge/Aray%C3%BCz-Qt6%20%2F%20OpenGL-41CD52.svg" alt="Arayüz: Qt6 / OpenGL"/>
    <a href="https://github.com/now2media/now2mix/releases/latest"><img src="https://img.shields.io/github/v/release/now2media/now2mix?label=Son%20S%C3%BCr%C3%BCm" alt="Son Sürüm"/></a>
  </p>
</div>

**now2mix**, **Qt6 / OpenGL** arayüzü ve **[now2sdk](https://sdk.now2media.com)** yayın motoru altyapısıyla geliştirilmiş, **Linux**, **Windows** ve **macOS** için ücretsiz ve açık kaynak canlı yayın yönetim/prodüksiyon (video switcher) yazılımıdır.

![now2mix 3 Monitörlü Stüdyo Kurulumu](now2mix-image/13.png)

---

## Doğrudan İndirme (Derlenmiş Hazır Paketler)

GitHub Releases üzerindeki resmi derlenmiş paketler **now2media tarafından lisanslanmış ve imzalanmış** olarak sunulur (**filigransız ve tamamen ücretsiz**). Derleyici veya SDK kurmadan doğrudan indirip çalıştırabilirsiniz:

| Platform | Paket | İndirme Bağlantısı |
|---|---|---|
| **Linux (x86_64 Taşınabilir Paket)** | `now2mix-linux-x86_64.tar.gz` | [Son Linux Sürümünü İndir](https://github.com/now2media/now2mix/releases/latest) |
| **Windows (x64 Taşınabilir Paket)** | `now2mix-win64.zip` | [Son Windows Sürümünü İndir](https://github.com/now2media/now2mix/releases/latest) |
| **macOS (Apple Silicon & Intel)** | `now2mix-macos-arm64.dmg` / `now2mix-macos-x86_64.dmg` | [Son macOS Sürümünü İndir](https://github.com/now2media/now2mix/releases/latest) |

> **Linux hızlı çalıştırma:** Arşivi açın ve klasör içindeki `./now2mix` dosyasını çalıştırın.  
> **Windows hızlı çalıştırma:** Arşivi açın ve `now2mix.exe` dosyasına çift tıklayın.  
> **macOS hızlı çalıştırma:** `.dmg` dosyasını açıp `now2mix.app` uygulamasını Uygulamalar klasörüne sürükleyin.

---

## 0.1.6 Yenilikleri

- **Özelleştirilebilir Multiview Sekmesi:** Çıkış Ayarları içinde 4/10/20/34 pencere düzeni seçimi, PVW/PGM konum ve yer değiştirme kontrolleri ile her pencere için ayrı kaynak atama özelliği eklendi.
- **10 Adet Hazır Lower-Third GFX Şablonu:** `templates/gfx/` altında önizleme görselleriyle birlikte birbirinden farklı 10 adet yayın KJ (`.gfxs`) şablonu eklendi ve Linux, Windows ve macOS çıktı paketlerine otomatik kopyalanması sağlandı.
- **CG Designer ile GFX Düzenleme:** GFX Editor sekmesine eklenen **Edit** butonuyla `.gfxs` grafiklerinin CG Designer üzerinde görsel olarak düzenlenip canlı olarak kanala aktarılması sağlandı.
- **Tam Ekran Tasarım Pencereleri:** **CG Designer** ve **Mixer Layers** pencereleri için büyütme ve tam ekran desteği açıldı.
- **Giriş Konumlandırma (PiP) ve Çift Yönlü Merge Geçişi:** Giriş ayarlarına hazır şablonlar, kırpma, kenarlık, köşe yuvarlama ve sürükleyip boyutlandırılabilen canlı önizleme tuvali içeren **Position / PiP** sekmesi ile PiP overlay (veya sahne katmanı) ve tam ekran arasında çift yönlü animasyonlu **Merge** geçişi eklendi.
- **Ubuntu 22.04 LTS ve Geniş Linux Uyumluluğu:** Linux dağıtım paketleri artık Ubuntu 22.04 LTS (`GLIBC 2.35`) üzerinde sistem GLIBC kütüphaneleri paketlenmeden derleniyor; `.deb` ve taşınabilir paketler Ubuntu 22.04+, Debian 12+, Fedora ve Arch sistemlerde sorunsuz çalışıyor.
- **KJ ve Çıkış İyileştirmeleri:** KJ (GFX/CG) girişlerinin PVW/PGM switcher hattına gönderilmesi kapatılıp yalnızca DSK/Overlay olarak kullanılması sağlandı; Outputs sekmesindeki başlatma/durdurma ve durum LED'leri sadeleştirildi; Add Input hızlı menü ilk satırı, başlık çubuğu ve çıkışta ayar kaydetme hataları giderildi.

---

## Özellikler ve Ekran Görüntüleri

### 1. Çoklu Monitör Stüdyosu: Multiview + Ana Konsol + Gerçek Zamanlı Video Scopes
Ana mikser penceresini; **Canlı Multiview** (PGM/PVW + giriş ızgarası, Tally çerçeveleri ve kaynak başı VU metreler) ve **Gerçek Zamanlı Video Scopes** (**Waveform**, **RGB Parade**, **Vectorscope**, **RGB Histogram**) ekranlarıyla birden fazla monitöre tam ekran olarak yayabilirsiniz:

![3 Monitörlü Multiview, Ana Konsol ve Video Scopes](now2mix-image/13.png)

---

### 2. Çift Ekranlı Canlı Yayın Mikseri ve Esnek Giriş Kartları
- Gerçek zamanlı timecode, çözünürlük/FPS bilgisi ve stereo/çok kanallı VU metrelerle bağımsız **Preview (PVW)** ve **Program (PGM)** monitörleri.
- **Mix / Crossfade**, **Wipe**, **Dip** ve kare dizili **Stinger Animasyon** destekli **CUT**, **AUTO** ve manuel **T-Bar** geçiş kontrolleri.
- Yumuşak geçiş (Smooth Fade) destekli **8 adet DSK / Overlay kanalı (`OV 1–8`)** ve 4 bağımsız çıkış veri yolu (`Out 1–4`).
- Zengin giriş kartları: **Video Dosyaları** (ilk karede duraklatılmış hazır bekleme, In/Out, Loop), **Blackmagic DeckLink SDI/HDMI**, **NDI**, **VTP**, **IP Akışları (SRT / RTMP / RTSP / UDP)**, **USB Kameralar**, **Görseller / `now2gfx` Animasyon Dizileri** ve **Çok Katmanlı Mixer Sahneleri**.

![Ana Switcher ve Giriş Kartları](now2mix-image/6.png)

![Çok Kanallı Kaynaklar ve Mixer Sahnesi ile Canlı Yayın](now2mix-image/12.png)

---

### 3. Çok Katmanlı Sahne ve PiP Kompozitör (10 Katmana Kadar Alfa Tuval)
Bir Mixer Sahnesi içinde GPU hızlandırmalı alfa tuval üzerinde en fazla 10 katmanı aynı anda konumlandırıp harmanlayın:
- Tek tıkla hazır yerleşimler: **Full Screen**, **PiP BR / BL / TR / TL**, **Split Left / Split Right**.
- En-boy oranı kilidiyle piksel bazlı **X / Y / Genişlik / Yükseklik**, **Up / Down** katman sırası, **%0–90 kenar kırpma (Crop)**, **Saydamlık (Opacity)**, **Çerçeve Kalınlığı & Rengi** ve **Köşe Yuvarlama (%)**.

![Çok Katmanlı Mixer Sahnesi Düzenleyicisi](now2mix-image/5.png)

---

### 4. 16 Kanallı Yayın Ses Konsolu ve Alt Kanal (Sub-Channel) Mikseri
- Her giriş için Soundcraft tarzı kanal fader şeritleri, **Master Fader**, **AFV** (Audio-Follow-Video), **ON** ve **PVW (PFL ön dinleme)** kontrolleri.
- Çok kanallı (`2–16 kanal`) SDI/NDI/Video kaynakları için stereo çift bağlama (**LINK 1-2**, **3 | 4**, **5 | 6**), alt kanal seviye fader'ları ve bus yönlendirmesi içeren açılır **Sub-Channel Mixer**.

![Ses Konsolu Sekmesi](now2mix-image/8.png)

![Açılır Alt Kanal Mikseri](now2mix-image/11.png)

![6 Kanallı Alt Mikser Şeritleri](now2mix-image/7.png)

---

### 5. Crosspoint Ses Matrisi ve Giriş Bazlı DSP
- Herhangi bir gömülü giriş ses kanalını (`In 1..16`) ana mikserin dilediğiniz çıkış kanalına (`Main Out 1..16`) yönlendirebileceğiniz etkileşimli **Crosspoint Matrisi**.
- Giriş Trim kazancı, **Dudak Senkronizasyonu için Ses Gecikmesi (Lip-Sync ms)**, kanal bazlı fader tablosu ve **Gate / Compressor / EQ** işlemcileri.

![Ses Crosspoint Matrisi](now2mix-image/9.png)

![Kanal Bazlı Faderlar ve Stereo Bağlama](now2mix-image/10.png)

---

### 6. Ana Yayın Formatı, Stinger ve Çoklu Çıkış Yolu (`Outputs 1–4`) Ayarları
- Ana prodüksiyon çözünürlüğünü ve kare hızını (**720p** – **4K**, **25p / 29.97p / 30p / 50p / 59.94p / 60p**) ve çok kanallı ses biçimini belirleyin.
- Özel süre ve kesme noktasıyla **Stinger Animasyon** klasörü tanımlayın.
- **4 bağımsız dahili çıkış yolunun (`Out 1–4`)** her biri için `Program`, `Program Clean`, `Preview` veya `Multiview` kaynağı ve bağımsız `Overlay 1–8` görünürlüğü seçin.

![Ana Format ve Çıkış Bus Ayarları](now2mix-image/4.png)

---

### 7. Çoklu Program / ISO Video Kaydı (3 Eşzamanlı Kayıtçı)
- İstediğiniz çıkış veri yolunu kaydeden **3 bağımsız eşzamanlı kayıtçı (`Recorder 1–3`)**.
- **MP4 / MKV / MOV / TS** konteyner seçimi, donanımsal/yazılımsal **H.264 / NVENC / AMF / QSV / VAAPI** kodek desteği, ses kanal haritalama ve kesintisiz otomatik parçalama (**Split min** + canlı manuel bölme).

![Çoklu Kayıt Ayarları](now2mix-image/3.png)

---

### 8. Eşzamanlı Çoklu Platform Canlı Yayını (5 Akışa Kadar)
- YouTube Live, Twitch, Facebook Live veya özel RTMP/RTMPS/SRT sunucularına **aynı anda 5 farklı hedefe** yayın gönderin.
- Her akış için ayrı çıkış bus seçimi, **Strict CBR**, preset/profile/tune (`zerolatency`) ince ayarları, özel kodlayıcı parametreleri ve yerel **`.mp4` yedek kayıt** özelliği.

![Çoklu Canlı Yayın (Live Stream) Ayarları](now2mix-image/2.png)

---

### 9. Harici Donanım, Ağ ve Çoklu Monitör Çıkışları
- **Blackmagic DeckLink SDI/HDMI**, **NDI**, **VTP**, **SRT (Caller / Listener)**, **İkincil Monitör Tam Ekran/Pencere Çıkışı**, **Canlı Multiview** ve **Video Scopes** için sınırsız yapılandırılabilir harici çıkış yuvası.
- Aktif çıkış yapılandırmaları ve çalışan durumlar uygulama yeniden başlatıldığında otomatik korunur.

![Harici Çıkışlar ve Çoklu Monitör Ayarları](now2mix-image/1.png)

---

## Kaynak Koddan Derleme (Build Guide)

`now2sdk` başlık dosyaları tamamen **kendi kendine yeterlidir** — `now2mix`'i derlemek için harici FFmpeg, SDL2, Cairo, ThorVG, NDI, DeckLink veya VTP header/kütüphane paketleri kurmanıza **gerek yoktur**. Yalnızca **CMake**, **C++20 derleyici** ve **Qt6** (`Widgets`, `OpenGL`, `OpenGLWidgets`, `Svg`) gereklidir.

### Adım 1 — Depoyu Klonlayın
```bash
git clone https://github.com/now2media/now2mix.git
cd now2mix
```

### Adım 2 — `now2sdk` Paketini İndirin ve Kopyalayın
1. **[https://sdk.now2media.com](https://sdk.now2media.com)** adresinden hedef platformunuza uygun güncel **now2sdk** arşivini (Linux ve/veya Windows x64) indirin.
2. İndirdiğiniz dosyaları proje kök dizininde hazır bulunan `SDK/` (Linux) ve/veya `win_SDK/` (Windows x64) klasörlerinin içine koyun:

```text
now2mix/
├── SDK/                  <-- Linux now2sdk dosyalarını buraya koyun
│   ├── header/               (now2sdk.h, LSwitcher.h, LMultiview.h, ...)
│   ├── libnow2sdk.so
│   ├── libnow2sdk_qt.so
│   └── *.so*                 (SDK çalışma zamanı kütüphaneleri)
├── win_SDK/              <-- Windows x64 now2sdk dosyalarını buraya koyun
│   ├── header/               (now2sdk.h, LSwitcher.h, LMultiview.h, ...)
│   ├── now2sdk.dll
│   ├── libnow2sdk.dll.a
│   ├── now2sdk_qt.dll
│   ├── libnow2sdk_qt.dll.a
│   └── *.dll                 (SDK çalışma zamanı DLL dosyaları)
└── ssl/                  <-- İsteğe bağlı: .pfx kod imzalama sertifikası (boşsa atlanır)
```

---

### Adım 3A — Linux Üzerinde Derleme (Terminal veya Qt Creator)

**Gereksinimler:**
- **Arch Linux:**
  ```bash
  sudo pacman -S cmake gcc qt6-base qt6-svg patchelf
  ```
- **Ubuntu / Debian:**
  ```bash
  sudo apt install build-essential cmake qt6-base-dev libqt6svg6-dev libqt6opengl6-dev patchelf
  ```

**Derleme Komutları:**
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

Derleme tamamlandığında taşınabilir Linux paketi otomatik olarak `build/now2mix/` klasöründe oluşturulur:
```bash
./build/now2mix/now2mix
```
*(Not: `win_SDK/` boşsa veya sistemde MinGW kurulu değilse, derleme sonundaki isteğe bağlı Windows çapraz derleme adımı hata vermeden otomatik atlanır.)*

---

### Adım 3B — Linux Üzerinden Windows x64 Çapraz Derleme (Cross-Compile)

**Gereksinimler:** MinGW-w64 (`x86_64-w64-mingw32-gcc`), `wget` veya `curl`, `zstd`, `python3` (ve `ssl/` içinde `.pfx` imzası kullanacaksanız isteğe bağlı `osslsigncode`).

Windows SDK dosyalarını `win_SDK/` içine koyduktan sonra tek komut yeterlidir:
```bash
./build_win64.sh
```
Script ilk çalıştırmada `download_win_qt_deps.sh` ile Windows Qt6 bağımlılıklarını `win_deps/mingw64/` içine otomatik indirir, `now2mix.exe`'yi derler, gerekli tüm DLL ve Qt eklentilerini `build_win64/now2mix/` klasöründe toplar; `ssl/` klasörü boşsa imzalama adımını otomatik atlar.

---

### Adım 3C — Doğrudan Windows Üzerinde Derleme (Qt Creator / MinGW 64-bit)

1. Windows SDK dosyalarını `win_SDK/` klasörüne koyun.
2. **Qt Creator** ile `CMakeLists.txt` dosyasını açıp **Qt6 MinGW 64-bit** kitini seçerek **Derle (Build)** deyin veya komut satırında çalıştırın:
```powershell
cmake -B build -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH="C:/Qt/6.8.0/mingw_64" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```
Çalıştırılabilir taşınabilir paket `build/now2mix/` dizininde hazırlanır.

---

## Resmi Derlemeler ve Kaynak Koddan Derleme Farkı (SDK Lisans Notu)

- **Resmi Sürümler ([GitHub Releases](https://github.com/now2media/now2mix/releases/latest)):** **now2media** tarafından gömülü SDK aktivasyon anahtarıyla derlenip sunulur; **tamamen ücretsiz ve filigransız** çalışır.
- **Kaynak Koddan Derleme:** `src/SdkLicense.h` dosyası güvenlik gereği Git deposunda yer almaz (`.gitignore`). Kendi bilgisayarınızda derlediğinizde uygulama eksiksiz derlenir ve tüm özellikleriyle çalışır, ancak `now2sdk` değerlendirme modu gereği ekranda `now2media` filigranı görünür. Kendi ticari ürünleriniz veya özel derlemeleriniz için SDK lisansı almak isterseniz **[https://sdk.now2media.com](https://sdk.now2media.com)** adresini ziyaret edebilirsiniz.

---

## Lisans

`now2mix`, **GNU General Public License v3.0 (GPLv3)** + **`now2sdk` Bölüm 7 Bağlama İstisnası** ile lisanslanmış özgür ve açık kaynak bir yazılımdır (ayrıntılar için [`LICENSE`](LICENSE) dosyasına bakın):

- Yazılımı ücretsiz kullanabilir, inceleyebilir, değiştirebilir ve paylaşabilirsiniz.
- **Açık Kaynak Zorunluluğu (Copyleft):** `now2mix` kodunu alıp değiştiren veya derleyip dağıtan herkes, **yaptığı tüm değişiklikleri ve kaynak kodunu yine GPLv3 lisansı altında açık kaynak olarak paylaşmak zorundadır**; kodu kapalı kaynak yapıp ticari ürün olarak satamaz.
- `now2sdk` motorunun kendisi tescilli yazılımdır ve now2sdk Yazılım Lisans Sözleşmesi kapsamındadır (`https://sdk.now2media.com`).
