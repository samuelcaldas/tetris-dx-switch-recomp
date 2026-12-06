"""TDD RED — testes que DEVEM falhar até a implementação existir.

Cada teste aqui é um AC de uma spec futura, marcado expectedFailure.
Quando a implementação ficar pronta, o teste passa e o expectedFailure
vira falha (porque o teste inesperadamente passou) — aí removemos o
decorador. Isso é intencional: é o sinal de GREEN.

Não apagar estes testes para "ficar verde". Eles são o backlog executável.
"""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]


def _exists(path):
    return (ROOT / path).exists()


class TestSwitchRuntimePending(unittest.TestCase):
    @unittest.expectedFailure
    def test_boot_title_pending(self):  # SPEC-002 AC-002.1
        self.assertTrue(_exists("src/generated/tetrisdx.c"))
        self.assertTrue(_exists("build/tetrisdx.nro"))

    # 2026-12-06: expectedFailure removido — os arquivos agora existem
    # (save.c, platform_switch.cpp, widescreen.c implementados pela
    # camada Switch). O teste passa de fato; manter o expectedFailure
    # seria um "unexpected success" e quebraria a suíte.
    def test_save_per_profile_pending(self):  # SPEC-007 AC-007.1
        self.assertTrue(_exists("src/switch/save.c"))

    def test_switch_build_pending(self):  # SPEC-010 AC-010.3
        self.assertTrue(_exists("src/switch/platform_switch.cpp"))

    def test_widescreen_pending(self):  # SPEC-004 AC-004.3
        self.assertTrue(_exists("src/switch/widescreen.c"))


if __name__ == "__main__":
    unittest.main()
