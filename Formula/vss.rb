class Vss < Formula
  desc "Very Simple Syntax (VSS) Programming Language"
  homepage "https://github.com/siddharth-1118/vss-language"
  version "3.5.0"

  on_macos do
    url "https://github.com/siddharth-1118/vss-language/releases/latest/download/vss-macos.tar.gz"
  end

  on_linux do
    url "https://github.com/siddharth-1118/vss-language/releases/latest/download/vss-linux-x64.tar.gz"
  end

  def install
    bin.install "vss"
    prefix.install "packages"
  end

  test do
    assert_match "VSS Programming Language", shell_output("#{bin}/vss version")
  end
end
