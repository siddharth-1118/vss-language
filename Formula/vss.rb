class Vss < Formula
  desc "Very Simple Syntax (VSS) Programming Language"
  homepage "https://github.com/siddharth-1118/vss-language"
  version "3.4.0-phase17-rc2"

  on_macos do
    on_arm do
      url "https://github.com/siddharth-1118/vss-language/releases/download/v3.4.0-phase17-rc2/vss-3.4.0-phase17-rc2-macos-arm64.tar.gz"
    end
    on_intel do
      url "https://github.com/siddharth-1118/vss-language/releases/download/v3.4.0-phase17-rc2/vss-3.4.0-phase17-rc2-macos-x64.tar.gz"
    end
  end

  on_linux do
    on_arm do
      url "https://github.com/siddharth-1118/vss-language/releases/download/v3.4.0-phase17-rc2/vss-3.4.0-phase17-rc2-linux-arm64.tar.gz"
    end
    on_intel do
      url "https://github.com/siddharth-1118/vss-language/releases/download/v3.4.0-phase17-rc2/vss-3.4.0-phase17-rc2-linux-x64.tar.gz"
    end
  end

  def install
    bin.install "vss"
    prefix.install "packages"
    prefix.install "runtime"
    prefix.install "examples"
  end

  test do
    assert_match "VSS Programming Language", shell_output("#{bin}/vss version")
  end
end
