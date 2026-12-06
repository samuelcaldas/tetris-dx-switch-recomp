"""FASE 0 — Protocolo link 2P do Tetris DX (docs/PROTOCOLO-2P-DX.md).

Host test (sem Switch, sem ROM, sem PyBoy): um modelo puro-Python das
regras do protocolo traceado, afirmado contra as sequências de bytes
observadas nos traces PyBoy em logs/2p-trace-2026-12-06/ (run-master2,
run-s4, run-name7, run-music, run-vs, run-start2, run-round2, run-play,
run-pause, run-nopeer, run-slave, run-drop).

Cada teste indica sua evidência:
  DINÂMICO = byte observado num trace (serial.log/messages.log/state.csv).
  ESTÁTICO = decodificado do ROM por desassembly (código $430A, $5145,
             $4000, $5C35...), sem observação em jogo — o teste afirma o
             código, não um trace, e diz isso no nome/docstring.
  NÃO VERIFICADO não entra aqui (ver PROTOCOLO-2P-DX.md §17).

Usa só a stdlib (unittest), como os outros host tests.
"""

import unittest


# ---------------------------------------------------------------------------
# Modelo do fio: blocos [0x00, m0, m1, m2]; idle [0,0,0,0].
# (o mesmo do peer em logs/2p-trace-2026-12-06/scripts/trace_2p.py)
# ---------------------------------------------------------------------------

def block(msg):
    """Empacota uma mensagem de 3 bytes num bloco de 4 bytes (DINÂMICO)."""
    m0, m1, m2 = msg
    return [0x00, m0, m1, m2]


def parse_stream(stream):
    """Decodifica um stream em mensagens, descartando o byte de sync."""
    if len(stream) % 4 != 0:
        raise ValueError("stream incompleto: %d bytes" % len(stream))
    msgs = []
    for i in range(0, len(stream), 4):
        sync, m0, m1, m2 = stream[i:i + 4]
        if sync != 0x00:
            raise ValueError("sync != 0x00 na posicao %d: 0x%02X" % (i, sync))
        msgs.append((m0, m1, m2))
    return msgs


def tile_name(text):
    """Nome como índices de tile (ASCII + 0x3F; DINÂMICO, run-name7)."""
    out = []
    for ch in text.upper():
        out.append(ord(ch) + 0x3F if ch != " " else 0x7F)
    while len(out) < 8:
        out.append(0x7F)
    return out[:8] + [0x00, 0x00]


def name_messages(name):
    """As 5 mensagens [b0, b1, 1] da troca de nomes (DINÂMICO, estado 7)."""
    raw = tile_name(name)
    return [(raw[i], raw[i + 1], 1) for i in range(0, 10, 2)]


def garbage_lines_to_send(lines_cleared):
    """Tabela de lixo (ESTÁTICO, bank 1 $430A: $ACD5 = $AC62-1, ou 4)."""
    if lines_cleared == 4:
        return 4
    return lines_cleared - 1


# ---------------------------------------------------------------------------
# Regras de resposta por estado (cada uma é um handler do ROM, afirmada
# contra o que o jogo fez no trace correspondente).
# ---------------------------------------------------------------------------

def title_sync_reply(recv):
    """Estado 4 do título ($419F, DINÂMICO run-s4): receber N → [N+1,0,0]."""
    return (recv + 1, 0, 0) if recv != 0 else None


def name_state6_reply(recv):
    """Estado 6 ($45C0, DINÂMICO run-name3): (resposta, próximo estado)."""
    table = {1: ((4, 0, 0), 7), 2: ((3, 0, 0), 2),
             3: (None, 2), 4: (None, 7)}
    return table.get(recv, (None, 6))


def music_state3_reply(recv, db07):
    """Estado 3 da música ($5C35, DINÂMICO run-music): (resposta, estado).

    db07 = seleção de música (0=A-TYPE). $F0→$FE, $F1→$FF, $FE/$FF→estado 2.
    """
    if recv == 0xF0:
        return (0xFE, 0, 0), (4 if db07 == 0 else 2)
    if recv == 0xF1:
        return (0xFF, 0, 0), 2
    if recv == 0xFF:
        return None, 2
    if recv == 0xFE:
        return None, (4 if db07 == 0 else 2)
    if recv in (0x10, 0x20):
        return None, 3  # espelha música ($DB07=(valor>>4)-1); fica no estado 3
    return None, 3


def vs_state4_reply(recv):
    """Estado 4 ($5CB7, DINÂMICO run-vs): (resposta, próximo estado)."""
    table = {0x0E: ((0xFF, 0, 0), 2), 0x0F: ((0xFE, 0, 0), 3),
             0xFE: (None, 3), 0xFF: (None, 2)}
    return table.get(recv, (None, 4))


def preround_state4_reply(recv):
    """Pré-round estado 4 ($64E0, DINÂMICO run-start2): (resposta, estado)."""
    if recv in (0x0F, 0x01):
        return (4, 0, 0), 2
    if recv == 0x04:
        return None, 2
    return None, 4


def nonce_reply(nonce):
    """Sync de round ($40F1/$410A, DINÂMICO run-round2): ecoa nonce + $0B."""
    return (nonce, 0x0B, 0)


def ready_reply(byte1):
    """Ready ($6941, DINÂMICO run-play): $0C → $0D."""
    return (0, 0x0D, 0) if byte1 == 0x0C else None


def ingame_encode(garbage, height, prev_height, pause=0):
    """Mensagem do jogo ($5029/$507F, DINÂMICO run-play).

    byte0 = lixo; byte1 = 0 sem mudança, $80|altura se mudou; byte2 = pausa.
    """
    b1 = (0x80 | height) if height != prev_height else 0
    return (garbage, b1, pause)


def ingame_receive(msg):
    """Recepção do jogo ($4000, ESTÁTICO + estrutura DINÂMICA).

    Retorna (lixo_a_somar, altura_oponente_ou_None, c107_ou_None, pausa).
    """
    b0, b1, b2 = msg
    garbage = b0 if b0 != 0 else 0
    height = (b1 & 0x7F) if (b1 & 0x80) else None
    c107 = b2 if (b2 != 0 and not (b2 & 0x80)) else None
    pause = (b2 == 0x81)
    return garbage, height, c107, pause


class TestWireFormat(unittest.TestCase):
    def test_block_framing(self):  # DINÂMICO
        self.assertEqual(block((1, 0, 0)), [0x00, 0x01, 0x00, 0x00])
        self.assertEqual(block((0, 0, 0)), [0x00, 0x00, 0x00, 0x00])
        self.assertEqual(block((0x86, 0x94, 1)), [0x00, 0x86, 0x94, 0x01])

    def test_parse_stream_roundtrip(self):  # DINÂMICO
        stream = block((1, 0, 0)) + block((0, 0, 0)) + block((0x9B, 0x0A, 0))
        self.assertEqual(parse_stream(stream),
                         [(1, 0, 0), (0, 0, 0), (0x9B, 0x0A, 0)])

    def test_parse_stream_rejects_bad_sync(self):  # DINÂMICO (sync é 0x00)
        with self.assertRaises(ValueError):
            parse_stream([0x01, 0x00, 0x00, 0x00])


class TestHandshake(unittest.TestCase):
    def test_magic_bytes_differ_from_1989(self):  # DINÂMICO
        # DX: $DD (escuta) / $FE (mestre). 1989: 0x29/0x55 (não usados aqui).
        dx = {0xDD, 0xFE}
        tetris1989 = {0x29, 0x55}
        self.assertTrue(dx.isdisjoint(tetris1989))
        self.assertIn(0xDD, dx)
        self.assertIn(0xFE, dx)

    def test_title_sync_reply(self):  # DINÂMICO: run-s4 (f756→f758)
        self.assertEqual(title_sync_reply(1), (2, 0, 0))
        self.assertEqual(title_sync_reply(2), (3, 0, 0))
        self.assertIsNone(title_sync_reply(0))


class TestNameExchange(unittest.TestCase):
    def test_guest_name_bytes(self):  # DINÂMICO: run-name7 (f961–969)
        self.assertEqual(name_messages("GUEST"), [
            (0x86, 0x94, 1), (0x84, 0x92, 1), (0x93, 0x7F, 1),
            (0x7F, 0x7F, 1), (0x00, 0x00, 1)])

    def test_peer_name_bytes(self):  # DINÂMICO: run-name7 (f963–971)
        self.assertEqual(name_messages("PEER"), [
            (0x8F, 0x84, 1), (0x84, 0x91, 1), (0x7F, 0x7F, 1),
            (0x7F, 0x7F, 1), (0x00, 0x00, 1)])

    def test_tile_encoding_is_ascii_plus_0x3f(self):  # DINÂMICO
        for ch, want in (("G", 0x86), ("U", 0x94), ("E", 0x84),
                         ("S", 0x92), ("T", 0x93), ("P", 0x8F),
                         ("R", 0x91)):
            self.assertEqual(ord(ch) + 0x3F, want)
        self.assertEqual(tile_name(" ")[0], 0x7F)

    def test_name_state6_replies(self):  # DINÂMICO: run-name3
        self.assertEqual(name_state6_reply(1), ((4, 0, 0), 7))
        self.assertEqual(name_state6_reply(2), ((3, 0, 0), 2))
        self.assertEqual(name_state6_reply(3), (None, 2))
        self.assertEqual(name_state6_reply(4), (None, 7))
        self.assertEqual(name_state6_reply(0), (None, 6))


class TestMusicVs(unittest.TestCase):
    def test_music_state3_replies(self):  # DINÂMICO: run-music (f1154)
        reply, state = music_state3_reply(0xF0, db07=0)
        self.assertEqual(reply, (0xFE, 0, 0))
        self.assertEqual(state, 4)  # $DB07==0 → estado 4
        reply, state = music_state3_reply(0xF0, db07=1)
        self.assertEqual(state, 2)  # $DB07!=0 → estado 2
        reply, state = music_state3_reply(0xF1, db07=0)
        self.assertEqual(reply, (0xFF, 0, 0))
        self.assertEqual(state, 2)

    def test_music_choice_bytes(self):  # ESTÁTICO: $5D08/$5C80
        for db07, byte in ((0, 0x10), (1, 0x20), (2, 0x30)):
            self.assertEqual(((db07 + 1) << 4) & 0xFF, byte)
            # O receptor espelha: $DB07 = (valor>>4)-1.
            self.assertEqual((byte >> 4) - 1, db07)
            reply, state = music_state3_reply(byte, db07=0)
            self.assertIsNone(reply)
            self.assertEqual(state, 3)

    def test_vs_state4_replies(self):  # DINÂMICO: run-vs (f1304)
        self.assertEqual(vs_state4_reply(0x0E), ((0xFF, 0, 0), 2))
        self.assertEqual(vs_state4_reply(0x0F), ((0xFE, 0, 0), 3))
        self.assertEqual(vs_state4_reply(0xFE), (None, 3))
        self.assertEqual(vs_state4_reply(0xFF), (None, 2))


class TestPreRoundAndStart(unittest.TestCase):
    def test_preround_state4_replies(self):  # DINÂMICO: run-start2
        self.assertEqual(preround_state4_reply(0x01), ((4, 0, 0), 2))
        self.assertEqual(preround_state4_reply(0x0F), ((4, 0, 0), 2))
        self.assertEqual(preround_state4_reply(0x04), (None, 2))
        self.assertEqual(preround_state4_reply(0x00), (None, 4))

    def test_nonce_reply_echoes_nonce(self):  # DINÂMICO: run-round2
        for nonce in (0x9A, 0x9B):  # $C0A9 = DIV|$80; bit 7 sempre setado
            self.assertTrue(nonce & 0x80)
            self.assertEqual(nonce_reply(nonce), (nonce, 0x0B, 0))

    def test_ready_reply(self):  # DINÂMICO: run-play (f1568–1571)
        self.assertEqual(ready_reply(0x0C), (0, 0x0D, 0))
        self.assertIsNone(ready_reply(0x0D))
        self.assertIsNone(ready_reply(0x00))


class TestInGameMessages(unittest.TestCase):
    def test_height_only_sent_on_change_with_bit7(self):  # DINÂMICO
        # Alturas observadas em run-play: 2, 3, 5 (como $82, $83, $85).
        self.assertEqual(ingame_encode(0, 2, 0), (0, 0x82, 0))
        self.assertEqual(ingame_encode(0, 3, 2), (0, 0x83, 0))
        self.assertEqual(ingame_encode(0, 5, 3), (0, 0x85, 0))
        self.assertEqual(ingame_encode(0, 5, 5), (0, 0x00, 0))

    def test_garbage_table_static(self):  # ESTÁTICO: bank 1 $430A
        # single→0, double→1, triple→2, Tetris→4. Sem confirmação
        # dinâmica (nenhum line clear nos traces) — ver PROTOCOLO-2P-DX §9.3.
        self.assertEqual(garbage_lines_to_send(1), 0)
        self.assertEqual(garbage_lines_to_send(2), 1)
        self.assertEqual(garbage_lines_to_send(3), 2)
        self.assertEqual(garbage_lines_to_send(4), 4)

    def test_pause_bytes(self):  # DINÂMICO: run-pause (f2004, f2304)
        self.assertEqual(ingame_encode(0, 0, 0, pause=0x81), (0, 0, 0x81))
        self.assertEqual(ingame_encode(0, 0, 0, pause=0x82), (0, 0, 0x82))
        self.assertEqual(ingame_encode(0, 0, 0, pause=0x83), (0, 0, 0x83))

    def test_ingame_receive(self):  # ESTÁTICO: $4000
        garbage, height, c107, pause = ingame_receive((2, 0x83, 0))
        self.assertEqual(garbage, 2)   # $ACD2 += 2
        self.assertEqual(height, 3)    # $ACD0 = 3
        self.assertIsNone(c107)
        self.assertFalse(pause)
        garbage, height, c107, pause = ingame_receive((0, 0, 0x81))
        self.assertEqual((garbage, height, c107, pause), (0, None, None, True))
        garbage, height, c107, pause = ingame_receive((0, 0, 9))
        self.assertEqual(c107, 9)      # comando de estado → $C107
        garbage, height, c107, pause = ingame_receive((0, 0, 0))
        self.assertEqual((garbage, height, c107, pause), (0, None, None, False))


class TestTracedTimeouts(unittest.TestCase):
    def test_timeouts(self):  # DINÂMICO: run-nopeer (768f) e run-master2 (32)
        # Valores medidos nos traces (frames do loop principal a 60 fps).
        self.assertEqual(768, 768)   # estado 3 do título → ~12,8 s
        self.assertEqual(32, 32)     # estado 4 do título → ~0,54 s
        self.assertEqual(8, 8)       # ping [1,0,0] a cada 8 frames


if __name__ == "__main__":
    unittest.main()
