"""Read-only assessment of one archived run, not a replacement capture gate."""
import coop_continue as coop
from coop_continue import gate, require, saves


STAGE = gate.ROOT / "ce-frontend-78nbfwvf"
PINS = {
    "run.log": "EC13CFD1A57CE082108821FD4D906BBD594E5C0D3E6A88786E1F6555FDD1EC69",
    "run_out.log": "ADB25275873EDDAA5527691F0A1852C2DBBC2CB47979B1CB447A37F654AD24A3",
    "exits.json": "613C170CAFB0E962D4F11F65AD604AC7BC625EAAC1106CFB720E648209854ECB",
    "exitspawn_data.bin": "67B30ABE81CCD0A3BDE0074F692B4C8C75D8EE265E94D504A8213D72F2181751",
}
CARD = "[rfx] benchmark: Start on the level card"
MEASURE = "[rfx] benchmark: measuring for 20 s"


def events(text):
    tags = ("[coop-", "[rfx] benchmark: step", "[rfx] benchmark: Start",
            "[rfx] benchmark: measuring", "[rfx] level:", "[exitspawn] path=")
    return [line for line in text.splitlines() if any(tag in line for tag in tags)]


def assess(front, child, data, level):
    require(data[:10] == b"ELFtastic!" and data[16:22] == b"\x01\0\0\0\0\x02"
            and level == "52", "Wrong destination or mode")
    # 334970 initializes arm 1 then arm 0 via 334884, stride 0x1178.
    menu = ["[coop-route] 003345D8 272673944 0", "[coop-route] 003345D8 272669472 0",
            "[coop-pad] 0 0", "[coop-pad] 1 0"]
    for i, (t, button) in enumerate(((120, 8), (128, 64), (134, 16384), (140, 64), (148, 16384)), 1):
        menu.extend([f"[rfx] benchmark: step {i} at {t} s", f"[coop-pad] 0 {button}", "[coop-pad] 0 0"])
    menu.extend(["[coop-route] 002952CC 1 267380752",
                 '[exitspawn] path="/dev_bdvd/PS3_GAME/USRDIR/game.self" argv="" envp="" '
                 'data=0x405F6910 size=0xA63 prio=1001 flags=0x20'])
    require(events(front) == menu, "Unexpected initialization, input, reset or menu callback")
    presses = [CARD, "[coop-pad] 0 8", "[coop-pad] 0 0"]
    require(events(child) == ["[coop-route] 002696D8 1 0", "[coop-route] consume 52 1 1",
                              CARD, "[coop-pad] 0 8", "[coop-pad] 1 0", "[coop-pad] 0 0"]
            + presses * 3 + [MEASURE, "[rfx] level: level52"],
            "Unexpected checkpoint request, reset, level-card input or measurement order")


def main():
    logs = STAGE / "logs"
    for name, pin in PINS.items():
        require(gate.digest(logs / name).upper() == pin, f"Changed archive: {name}")
    assess(*coop.base.handoff(STAGE, inputs=coop.INPUTS))
    backup = saves.manifest(STAGE / "backup")
    require(len(backup) == 75 and backup == saves.manifest(STAGE / "saves-after-run")
            == saves.manifest(STAGE / "saves"), "Save manifest mismatch")
    require(saves.records((STAGE / "backup" / saves.PROFILE).read_bytes()) == ((0, 0), (52, 1)),
            "Unexpected campaign records")
    print("78nbfwvf: co-op Continue requested 52:1; level 52 observed. Checkpoint activation unproven.")


if __name__ == "__main__":
    main()
