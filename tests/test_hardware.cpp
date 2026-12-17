#include <doctest/doctest.h>

#include "helpers.hpp"
#include "system.hpp"

using namespace cs;

namespace {

// A fake /sys tree.
struct Sys {
  test::TempDir tmp;
  fs::path root = tmp.path();
  void file(const std::string& rel, const std::string& text) { test::write(root / "sys" / rel, text + "\n"); }
  void chassis(int type) { file("class/dmi/id/chassis_type", std::to_string(type)); }
  void board(const std::string& name) { file("class/dmi/id/board_name", name); }
  void battery() { file("class/power_supply/BAT0/type", "Battery"); }
  void mains() { file("class/power_supply/AC/type", "Mains"); }
  void gpu(const std::string& slot, const std::string& vendor, const std::string& device = "0x1234",
           const std::string& cls = "0x030000") {
    file("bus/pci/devices/" + slot + "/class", cls);
    file("bus/pci/devices/" + slot + "/vendor", vendor);
    file("bus/pci/devices/" + slot + "/device", device);
  }
  Hardware hw() const { return detect_hardware(root); }
};

Detect detect(Strings vendors = {}, std::optional<bool> discrete = {}, Strings chassis = {}, std::string board = {},
              std::optional<bool> fallback = {}) {
  Detect d;
  d.gpu_vendor = std::move(vendors);
  d.discrete_gpu = discrete;
  d.chassis = std::move(chassis);
  d.board = std::move(board);
  d.fallback = fallback;
  return d;
}

Hardware hardware(Strings vendors, bool discrete, std::string chassis, std::string board) {
  Hardware h;
  h.gpu_vendors = std::move(vendors);
  h.discrete_gpu = discrete;
  h.chassis = std::move(chassis);
  h.board = std::move(board);
  return h;
}

}  // namespace

TEST_SUITE("hardware") {

TEST_CASE("desktop with a discrete AMD card") {
  Sys s;
  s.chassis(3);
  s.board("ROG STRIX B650E-F GAMING WIFI");
  s.mains();
  s.gpu("0000:03:00.0", "0x1002");
  s.file("bus/pci/devices/0000:03:00.0/mem_info_vram_total", "17163091968");
  s.file("bus/pci/devices/0000:00:01.0/class", "0x060400");  // a bridge, not a display controller
  s.file("bus/pci/devices/0000:00:01.0/vendor", "0x1022");
  const Hardware hw = s.hw();
  CHECK(hw.chassis == "desktop");
  CHECK(hw.board == "ROG STRIX B650E-F GAMING WIFI");
  CHECK(hw.gpu_vendors == Strings{"amd"});
  CHECK(hw.discrete_gpu);
  CHECK(hw.summary() == "desktop · board ROG STRIX B650E-F GAMING WIFI · GPU amd (discrete)");
}

TEST_CASE("an AMD APU with a small VRAM carve-out is not discrete") {
  Sys s;
  s.chassis(10);
  s.gpu("0000:05:00.0", "0x1002");
  s.file("bus/pci/devices/0000:05:00.0/mem_info_vram_total", "536870912");
  const Hardware hw = s.hw();
  CHECK(hw.chassis == "laptop");
  CHECK(hw.gpu_vendors == Strings{"amd"});
  CHECK_FALSE(hw.discrete_gpu);
}

TEST_CASE("a battery makes it a laptop whatever the DMI chassis says") {
  Sys s;
  s.chassis(3);
  s.battery();
  CHECK(s.hw().chassis == "laptop");
}

TEST_CASE("chassis types") {
  for (int t : {3, 4, 5, 6, 7, 13, 15, 16, 17, 23, 24, 35, 36}) {
    Sys s;
    s.chassis(t);
    CHECK_MESSAGE(s.hw().chassis == "desktop", "type " << t);
  }
  for (int t : {8, 9, 10, 11, 14, 30, 31, 32}) {
    Sys s;
    s.chassis(t);
    CHECK_MESSAGE(s.hw().chassis == "laptop", "type " << t);
  }
  for (int t : {1, 2, 12, 99}) {
    Sys s;
    s.chassis(t);
    CHECK_MESSAGE(s.hw().chassis == "other", "type " << t);
  }
}

TEST_CASE("an empty /sys gives an 'other' machine with no GPU") {
  Sys s;
  const Hardware hw = s.hw();
  CHECK(hw.chassis == "other");
  CHECK(hw.board.empty());
  CHECK(hw.gpu_vendors.empty());
  CHECK_FALSE(hw.discrete_gpu);
  CHECK(hw.summary() == "other · board ? · GPU none");
}

TEST_CASE("NVIDIA is always discrete - Intel only for Arc - others are reported as 'other'") {
  {
    Sys s;
    s.gpu("0000:00:02.0", "0x8086", "0x4680");  // Alder Lake iGPU
    s.gpu("0000:01:00.0", "0x10de", "0x2684", "0x030200");  // 3D controller class
    const Hardware hw = s.hw();
    CHECK(hw.gpu_vendors == Strings{"intel", "nvidia"});
    CHECK(hw.discrete_gpu);
  }
  {
    Sys s;
    s.gpu("0000:00:02.0", "0x8086", "0x4680");
    CHECK_FALSE(s.hw().discrete_gpu);
  }
  {
    Sys s;
    s.gpu("0000:03:00.0", "0x8086", "0x56a0");  // Arc A770
    CHECK(s.hw().discrete_gpu);
  }
  {
    Sys s;
    s.gpu("0000:00:0f.0", "0x15ad");  // VMware SVGA
    const Hardware hw = s.hw();
    CHECK(hw.gpu_vendors == Strings{"other"});
    CHECK_FALSE(hw.discrete_gpu);
  }
}

TEST_CASE("detect_matches: no conditions uses `default`") {
  const Hardware hw = hardware({"amd"}, true, "desktop", "B650M-A");
  std::string why = "stale";
  CHECK_FALSE(detect_matches(detect(), hw, &why));
  CHECK(why.empty());
  CHECK(detect_matches(detect({}, {}, {}, {}, true), hw, &why));
  CHECK_FALSE(detect_matches(detect({}, {}, {}, {}, false), hw, nullptr));
}

TEST_CASE("detect_matches: every condition must hold") {
  const Hardware amd_desktop = hardware({"amd"}, true, "desktop", "ROG STRIX B650M-A WIFI");
  const Hardware intel_laptop = hardware({"intel"}, false, "laptop", "20XW0026GE");
  std::string why;

  CHECK(detect_matches(detect({"amd"}), amd_desktop, &why));
  CHECK(why == "amd GPU");
  CHECK_FALSE(detect_matches(detect({"amd", "nvidia"}), intel_laptop, &why));
  CHECK(why == "no amd/nvidia GPU");
  CHECK(detect_matches(detect({"nvidia", "intel"}), intel_laptop, nullptr));

  CHECK(detect_matches(detect({}, true), amd_desktop, &why));
  CHECK(why == "discrete GPU");
  CHECK_FALSE(detect_matches(detect({}, true), intel_laptop, &why));
  CHECK(why == "no discrete GPU");
  CHECK(detect_matches(detect({}, false), intel_laptop, &why));
  CHECK(why == "no discrete GPU");
  CHECK_FALSE(detect_matches(detect({}, false), amd_desktop, &why));
  CHECK(why == "has a discrete GPU");

  CHECK(detect_matches(detect({}, {}, {"desktop", "other"}), amd_desktop, &why));
  CHECK(why == "desktop");
  CHECK_FALSE(detect_matches(detect({}, {}, {"desktop"}), intel_laptop, &why));
  CHECK(why == "not a desktop");

  // `board` is a case-insensitive regex search
  CHECK(detect_matches(detect({}, {}, {}, "b650m-a"), amd_desktop, &why));
  CHECK(why == "motherboard matches");
  CHECK(detect_matches(detect({}, {}, {}, "^ROG .*B650"), amd_desktop, nullptr));
  CHECK_FALSE(detect_matches(detect({}, {}, {}, "X670"), amd_desktop, &why));
  CHECK(why == "different motherboard");
  CHECK_FALSE(detect_matches(detect({}, {}, {}, "("), amd_desktop, &why));  // invalid regex never matches

  // all together; the first failing condition is the reason
  CHECK(detect_matches(detect({"amd"}, true, {"desktop"}, "B650"), amd_desktop, &why));
  CHECK(why == "amd GPU, discrete GPU, desktop, motherboard matches");
  CHECK_FALSE(detect_matches(detect({"amd"}, true, {"laptop"}, "B650"), amd_desktop, &why));
  CHECK(why == "not a laptop");

  // with conditions, `default` is not used
  CHECK_FALSE(detect_matches(detect({"nvidia"}, {}, {}, {}, true), amd_desktop, nullptr));
}

TEST_CASE("modified backup files are read from pacman -Qii output") {
  const std::string out = R"(Name            : pacman
Backup Files    : /etc/makepkg.conf [unmodified]
                  /etc/pacman.conf [modified]
Name            : filesystem
Backup Files    : /etc/fstab [modified]
                  /etc/group [modified]
                  /etc/hosts [unmodified]
Name            : other
Backup Files    : /etc/pacman.conf [modified]
Description     : something [modified]
)";
  CHECK(parse_modified_backup_files(out) == Strings{"/etc/fstab", "/etc/group", "/etc/pacman.conf"});
  CHECK(parse_modified_backup_files("").empty());
}

TEST_CASE("AppImage patterns match case-insensitively") {
  CHECK(appimage_matches("antra*", "Antra-Linux.AppImage"));
  CHECK(appimage_matches("*.appimage", "Tool.AppImage"));
  CHECK_FALSE(appimage_matches("antra*", "other.AppImage"));
}

}  // TEST_SUITE
