"""No real game, desktop or saves."""
import os
import unittest
from unittest.mock import patch

import play
import test_capture
import york_ab


class PlayTests(unittest.TestCase):
    def setUp(self):
        test_capture.CaptureTests.setUp(self)
        self.stage = self.root / "user-play-11"
        (self.root / r"PS3_GAME\USRDIR\packed\levels\level20").mkdir()
        host = self.root / "r1_ce_play.exe"
        mapping = self.root / "play.map"
        host.write_bytes(b"fake play")
        mapping.write_bytes(b"fake map")
        hand = play.capture.INPUTS[play.HAND][0]
        hand.write_bytes(bytes([1]) * 64)
        play.capture.INPUTS[play.HAND] = hand, play.capture.digest(hand).upper()
        pins = tuple(play.capture.digest(p).upper() for p in (host, mapping))
        ffx = self.root / "ffx_vk.dll"
        ffx.write_bytes(b"fake ffx")
        changes = patch.multiple(play, STAGE=self.stage, BUILD=self.root, REVIEW=pins, FFX_VK_SOURCE=ffx,
                                 FFX_VK_SHA256=play.capture.digest(ffx).upper())
        changes.start()
        self.addCleanup(changes.stop)
        mock = patch.object(play.subprocess, "run")
        self.run_game = mock.start()
        self.addCleanup(mock.stop)
        home = patch.dict(os.environ, USERPROFILE=str(self.root))   # no real Saved Games settings.bat
        home.start()
        self.addCleanup(home.stop)

    def test_offline_default_and_changed_build(self):
        play.main([])
        self.assertFalse(self.stage.exists())
        (self.root / "r1_ce_play.exe").write_bytes(b"changed")
        with self.assertRaisesRegex(RuntimeError, "Changed play input"):
            play.main(["--play"])
        self.run_game.assert_not_called()

    def test_york_rejects_upscaled_720p_window(self):
        log = self.root / "render.log"
        log.write_text("output 1920x1080, guest frame 1280x720 rendered at 1280x720")
        with self.assertRaisesRegex(RuntimeError, "1080p"):
            york_ab.verify_render(log, False)
        log.write_text("output 1920x1080, guest frame 1280x720 rendered at 1920x1080")
        york_ab.verify_render(log, False)

    def test_york_slowest_percent_rounds_up(self):
        avg, low, p99, missed = york_ab.metrics([10] * 99 + [20, 30])
        self.assertAlmostEqual(avg, 101000 / 1040)
        self.assertEqual((low, p99), (40, 20))
        self.assertAlmostEqual(missed, 200 / 101)

    def test_york_waits_without_holding_the_slot(self):
        lock = self.root / "RUN.lock"
        loads = iter((99, 30, 29))

        def load(interval):
            self.assertFalse(lock.exists())
            return next(loads)

        with patch.object(york_ab, "LOCK", lock), patch.object(york_ab.psutil, "cpu_percent", load), \
                patch.object(york_ab.psutil, "process_iter", return_value=[]):
            with york_ab.acquire():
                self.assertTrue(lock.exists())
            self.assertIsNone(next(loads, None))

    def test_profile_still_waits_for_another_game(self):
        lock = self.root / "RUN.lock"
        game = type("Process", (), {"info": {"name": "Resistance3.exe"}})()
        with patch.object(york_ab, "LOCK", lock), \
                patch.object(york_ab.psutil, "process_iter", side_effect=[[game], []]), \
                patch.object(york_ab.psutil, "cpu_percent") as load, \
                patch.object(york_ab.time, "sleep") as wait:
            with york_ab.acquire(profile=True):
                wait.assert_called_once_with(2)
                load.assert_not_called()

    def test_training_uses_private_stage_and_forwards_mode(self):
        import profile_level40 as profile
        from contextlib import nullcontext

        lock = self.root / "RUN.lock"
        with patch.multiple(profile, BASE=self.root, LOCK=lock), \
                patch.object(play, "inputs", return_value={}) as inputs, \
                patch.object(play, "stage_files") as stage, \
                patch.object(play.capture, "verify_saves"), \
                patch.object(play.capture, "exclusive_slot", return_value=nullcontext()), \
                patch.object(profile.desktop, "run_isolated") as isolated:
            profile.run(training=True)
            inputs.assert_called_once_with(True, True, training=True)
            args, kwargs = isolated.call_args
            self.assertIn("--train", args[0])
            self.assertNotEqual(kwargs["cwd"], profile.stage_path(False))
            stage.assert_called_once_with({}, kwargs["cwd"])
            self.assertFalse(lock.exists())
            self.run_game.assert_not_called()

    def test_play_is_private_interactive_and_persistent(self):
        play.main(["--prepare"])
        self.run_game.assert_not_called()
        with patch.dict(os.environ, dict(PS3_GAMEDATA_ROOT="outside", RFOM_BENCH="1",
                                        PAD_SCRIPT="0:START", PAD_STICK="1", YDKJ_INJECT_PAD="1",
                                        PS3RECOMP_VULKAN_HEADLESS="1", FREEZE_RELAUNCH="10")):
            play.main(["--play"])
        args, options = self.run_game.call_args
        self.assertEqual(args[0], [self.stage / play.HOST, self.stage / play.ELF])
        self.assertNotIn("timeout", options)
        env = options["env"]
        self.assertEqual(env["PS3RECOMP_VULKAN_HEADLESS"], "0")
        self.assertEqual(env["RSX_DISPLAY"], "windowed")
        self.assertEqual((env["RSX_WINDOW"], env["RSX_SCALE"]), ("1920x1080", "1.5"))
        self.assertEqual((env["RSX_SHADOW_PCF"], env["RSX_SHADOW_SCALE"]), ("1", "0"))
        self.assertEqual(env["PS3RECOMP_VK_CACHE_DIR"], str(self.stage / "cache"))
        self.assertEqual(env["RSX_FP_ROUND_HALF"], "1")
        self.assertEqual((env["PS3_MUTE"], env["PORT_VOLUME"]), ("1", "0"))
        self.assertNotIn("PS3_ARGV", env)
        self.assertEqual(env["PS3_GAMEDATA_ROOT"], str(self.stage / "saves"))
        self.assertEqual(env["RFOM_SAVE_DIR"], env["PS3_GAMEDATA_ROOT"])
        for key in ("RFOM_BENCH", "PAD_SCRIPT", "PAD_STICK", "YDKJ_INJECT_PAD", "FREEZE_RELAUNCH"):
            self.assertNotIn(key, env)
        self.assertEqual((self.stage / r"logs\play.bin").read_bytes()[16:21], b"\0\0\0\0\x14")
        save = self.stage / r"saves\slot00"
        save.write_bytes(b"progress")
        play.main(["--play", "--soft-shadows"])
        self.assertEqual(self.run_game.call_args.kwargs["env"]["RSX_SHADOW_PCF"], "3")
        self.assertEqual(save.read_bytes(), b"progress")
        play.capture.verify_saves(self.original)

    def test_menu_stages_both_images_without_york_overrides(self):
        build = self.root / "phase-b-session" / "host"
        build.mkdir(parents=True)
        paths = [build / "r1_ce_play.exe", build / "play.map", self.root / play.EBOOT]
        paths[-1].parent.mkdir()
        for path in paths:
            path.write_bytes(path.name.encode())
        pins = tuple(play.capture.digest(path).upper() for path in paths)
        with patch.object(play.capture, "PORT", self.root), patch.object(play, "MENU_REVIEW", pins):
            play.main(["--menu", "--prepare"])
            self.run_game.assert_not_called()
            play.main(["--menu", "--play"])
        args, opts = self.run_game.call_args
        stage = opts["cwd"]
        self.assertEqual(args[0], [stage / play.HOST, "--menu"])
        self.assertFalse(self.stage.exists())
        for image in (play.ELF, play.EBOOT):
            self.assertTrue((stage / image).is_file())
        for name in (play.HAND, r"logs\play.bin"):
            self.assertFalse((stage / name).exists())
        for key in ("PS3_BOOT_PATH", "PS3_ARGV", "PS3_EXITSPAWN_DATA"):
            self.assertNotIn(key, opts["env"])
        self.assertEqual(opts["env"]["RFOM_SAVE_DIR"], str(stage / "saves"))
        self.assertEqual(opts["env"]["PS3_MUTE"], "1")
        with patch.dict(os.environ, RFOM_SKIP_INTRO="0"):
            self.assertEqual(play.environment(menu=True)["RFOM_SKIP_INTRO"], "0")
        with patch.object(play.capture, "PORT", self.root), patch.object(play, "MENU_REVIEW", pins):
            play.main(["--york", "--play", "--sound"])
        args, opts = self.run_game.call_args
        self.assertEqual(args[0], [stage / play.HOST, "--york"])
        self.assertTrue((stage / play.HAND).exists())
        self.assertNotIn("PS3_MUTE", opts["env"])
        self.assertNotIn("PORT_VOLUME", opts["env"])
        self.assertEqual(opts["env"]["R1_CE_INTERACTIVE_AUDIO"], "1")

    def test_verified_seed_never_replaces_learned_pipelines(self):
        seed = self.root / "phase-b-york-independent" / "vk_pipelines.bin"
        seed.parent.mkdir()
        seed.write_bytes(b"reviewed")
        cache = self.stage / "cache" / seed.name
        with self.assertRaisesRegex(RuntimeError, "Changed York pipeline seed"):
            play.main(["--prepare"])
        self.assertFalse(cache.exists())
        with patch.object(play, "YORK_SEED_SHA256", play.capture.digest(seed)):
            play.main(["--prepare"])
            self.assertEqual(cache.read_bytes(), seed.read_bytes())
            cache.write_bytes(b"learned")
            play.main(["--prepare"])
            self.assertEqual(cache.read_bytes(), b"learned")
        self.run_game.assert_not_called()

    def test_private_hdd1_follows_staged_profile(self):
        play.main(["--prepare"])
        profile = self.stage / r"saves\dev_hdd0\home\00000001\savedata\BCUS98107_PROFILE\PROFILE.SAV"
        profile.parent.mkdir(parents=True, exist_ok=True)
        profile.write_bytes(b"local progress")
        handoff = self.stage / r"hdd1\cache\BCUS98107\PROFILE.SAV"
        with patch.dict(os.environ, PS3_HDD1_ROOT="outside"):
            play.main(["--play"])
        self.assertEqual(self.run_game.call_args.kwargs["env"]["PS3_HDD1_ROOT"], str(self.stage / "hdd1"))
        self.assertEqual(handoff.read_bytes(), profile.read_bytes())
        profile.unlink()
        play.main(["--prepare"])
        self.assertFalse(handoff.exists())

    def test_display_settings_keep_private_launch_constraints(self):
        with patch.dict(os.environ, dict(RFOM_HDR="auto", RFOM_HDR_PAPER="250",
                                        PORT_HDR_PEAK="800", RFOM_HDR_SAT="1.2",
                                        RFOM_SHADOW_SCALE="8", RFOM_MENU_ASPECT="0",
                                        RFOM_BENCH="1", RSX_HDR_HUE="0.2")):
            play.main(["--play", "--window", "3440X1440"])
        env = self.run_game.call_args.kwargs["env"]
        self.assertEqual(env["RSX_WINDOW"], "3440x1440")
        self.assertEqual(env["RSX_SHADOW_SCALE"], env["RSX_SCALE"])
        self.assertEqual(env["RFOM_MENU_ASPECT"], "0")
        self.assertEqual((env["RSX_HDR"], env["RSX_HDR_WHITE"], env["RSX_HDR_PEAK"]), ("1", "250", "800"))
        self.assertNotIn("RSX_HDR_HUE", env)
        self.assertNotIn("RFOM_BENCH", env)

    def test_hdr_env_follows_old_rules(self):
        cases = [
            (dict(RFOM_HDR="on", RFOM_HDR_PAPER="1000", PORT_HDR_PEAK="650,5", RFOM_HDR_SAT="0,8"),
             dict(RSX_HDR="1", RSX_HDR_WHITE="500", RSX_HDR_PEAK="650.5", RFOM_HDR_SAT="0.8")),
            (dict(PORT_HDR="2", PORT_HDR_PAPER="20", RFOM_HDR_SAT="5"),
             dict(RSX_HDR="1", RSX_HDR_WHITE="80", RFOM_HDR_SAT="2")),
            (dict(RFOM_HDR="SCRGB", RFOM_HDR_PAPER="abc", RFOM_HDR_PEAK="-5", PORT_HDR_SAT="grey"),
             dict(RSX_HDR="1", RFOM_HDR_SAT="1")),
            (dict(RFOM_HDR="off", RFOM_HDR_PAPER="203.5nits", RFOM_HDR_PEAK="0"),
             dict(RSX_HDR_WHITE="203.5")),
        ]
        for given, want in cases:
            with self.subTest(given=given), patch.dict(os.environ, given):
                env = play.environment()
                for key in ("RSX_HDR", "RSX_HDR_WHITE", "RSX_HDR_PEAK", "RFOM_HDR_SAT"):
                    self.assertEqual(env.get(key), want.get(key), key)

    def test_res_scale_follows_old_clamp(self):
        cases = [("2", "2"), ("1.25x", "1.25"), ("9", "4"), ("4.0001", "4"), ("0.5", "1"), ("-3", "1"),
                 ("abc", "1"), ("", "1"), ("nan", "1"), ("inf", "4"), ("0x2", "2"), ("1e0", "1"), ("3,5", "3")]
        for given, want in cases:
            with self.subTest(given=given), patch.dict(os.environ, dict(RSX_RES_SCALE=given)):
                self.assertEqual(play.environment()["RSX_SCALE"], want)
        with patch.dict(os.environ, {}, clear=False):
            os.environ.pop("RSX_RES_SCALE", None)
            self.assertEqual(play.environment()["RSX_SCALE"], "1.5")
        with patch.dict(os.environ, dict(RSX_RES_SCALE="3", RFOM_SHADOW_SCALE="8")):
            self.assertEqual(play.environment()["RSX_SHADOW_SCALE"], "3")

    def test_upscale_share_folds_into_scale(self):
        # V1 phase 6a: the share picks the smallest CE FSR step at or above it; the rest is folded into RSX_SCALE
        cases = [(dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="2"), ("3", "performance")),
                 (dict(RSX_RES_SCALE="2", RSX_UPSCALE="0.667", RSX_FSR="1"), ("2", "quality")),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.55", RSX_FSR="1"), ("2.805", "balanced")),
                 (dict(RSX_RES_SCALE="2", RSX_UPSCALE="0.9", RSX_FSR="1"), ("1.8", None)),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.1", RSX_FSR="1"), ("1.98", "performance")),
                 (dict(RSX_RES_SCALE="4", RSX_UPSCALE="0.25", RSX_FSR="1"), ("2.64", "performance")),
                 (dict(RSX_RES_SCALE="1.5", RSX_UPSCALE="0.5", RSX_FSR="1"), ("1.5", "performance")),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="0"), ("3", None)),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="1", RSX_FSR="2"), ("3", None)),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="abc", RSX_FSR="2"), ("3", None)),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="2", R1_CE_UPSCALE_FIT="0"), ("3", None)),
                 (dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="2", R1_CE_FSR_UPSCALE="0"), ("1.5", None))]
        for given, want in cases:
            with self.subTest(given=given), patch.dict(os.environ, given):
                os.environ.pop("FSR_MODE", None)
                env = play.environment()
                self.assertEqual((env["RSX_SCALE"], env.get("FSR_MODE")), want)
                self.assertNotIn("RSX_UPSCALE", env)
        with patch.dict(os.environ, dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="2", RFOM_SHADOW_SCALE="8")):
            self.assertEqual(play.environment()["RSX_SHADOW_SCALE"], "3")
        # V11: no RFOM_SHADOW_SCALE = OLD's min(RSX_RES_SCALE, 2) from the pre-fit scale
        for given, want in ((dict(RSX_RES_SCALE="3", RSX_UPSCALE="0.5", RSX_FSR="2"), ("2", "3")),
                            (dict(RSX_RES_SCALE="1.5"), ("1.5", "1.5")),
                            (dict(RSX_RES_SCALE="3", RFOM_SHADOW_SCALE="0.5"), ("1", "3"))):
            with self.subTest(given=given), patch.dict(os.environ, given):
                if "RFOM_SHADOW_SCALE" not in given:
                    os.environ.pop("RFOM_SHADOW_SCALE", None)
                env = play.environment()
                self.assertEqual((env["RSX_SHADOW_SCALE"], env["RSX_SCALE"]), want)

    def test_audio_buffer_follows_old_name(self):
        cases = [("80", "80"), ("150", "150"), (" 200ms", "200"), ("5", "20"), ("900", "500"), ("abc", "20")]
        for given, want in cases:
            with self.subTest(given=given), patch.dict(os.environ, dict(PORT_AUDIO_BUFFER_MS=given)):
                env = play.environment()
                self.assertEqual(env.get("AUDIO_BUF_MS"), want)
                self.assertNotIn("PORT_AUDIO_BUFFER_MS", env)
        with patch.dict(os.environ, {}, clear=False):
            os.environ.pop("PORT_AUDIO_BUFFER_MS", None)
            os.environ.pop("AUDIO_BUF_MS", None)
            self.assertNotIn("AUDIO_BUF_MS", play.environment())

    def test_window_env_follows_old(self):
        for given, want in (("borderless", "borderless"), ("FullScreen", "borderless"), ("1", "borderless"),
                            ("windowed", "windowed"), ("exclusive", "windowed"), ("0", "windowed"), ("", "windowed")):
            with self.subTest(given=given), patch.dict(os.environ, dict(RSX_DISPLAY=given)):
                self.assertEqual(play.environment()["RSX_DISPLAY"], want)
                self.assertEqual(play.environment(menu=True)["RSX_DISPLAY"], "windowed")
        good = dict(RSX_MONITOR="2", RSX_RESIZABLE="0", RSX_ALT_ENTER="0", RSX_WINDOW_REMEMBER="1")
        with patch.dict(os.environ, good):
            env = play.environment()
            for key, value in good.items():
                self.assertEqual(env.get(key), value, key)
        with patch.dict(os.environ, dict(RSX_MONITOR="x", RSX_RESIZABLE="2", RSX_ALT_ENTER="", RSX_WINDOW_REMEMBER="no")):
            env = play.environment()
            for key in good:
                self.assertNotIn(key, env)

    def test_timing_overrides_keep_private_cap(self):
        with patch.dict(os.environ, dict(RFOM_LIMITER_DEADLINE="0", RFOM_WAITFLIP_FREE="1",
                                        RFOM_AI_RATE30="0", RFOM_FPS="120")):
            play.main(["--play"])
        env = self.run_game.call_args.kwargs["env"]
        self.assertEqual(env["RFOM_LIMITER_DEADLINE"], "0")
        self.assertEqual(env["RFOM_WAITFLIP_FREE"], "1")
        self.assertEqual(env["RFOM_AI_RATE30"], "0")
        self.assertEqual(env["RFOM_FPS"], "60")
        with patch.dict(os.environ, dict(RFOM_WAITFLIP_FREE="0junk")):
            self.assertNotIn("RFOM_WAITFLIP_FREE", play.environment())

    def test_present_grade_env_passes_validated(self):
        with patch.dict(os.environ, dict(PS3_DISPLAY_GAMMA="0.8", RFOM_LUT="custom", RFOM_LUT_MIX="50",
                                        RFOM_GAMMA_PASS="0", RFOM_CVD_PASS="0", RSX_SHARPEN="0.25",
                                        RFOM_SHARPEN_PASS="0")):
            env = play.environment()
        self.assertEqual((env["PS3_DISPLAY_GAMMA"], env["RFOM_LUT"], env["RFOM_LUT_MIX"]), ("0.8", "custom", "50"))
        self.assertEqual((env["RFOM_GAMMA_PASS"], env["RFOM_CVD_PASS"]), ("0", "0"))
        self.assertEqual((env["RSX_SHARPEN"], env["RFOM_SHARPEN_PASS"]), ("0.25", "0"))
        with patch.dict(os.environ, dict(PS3_DISPLAY_GAMMA="1e9", RFOM_LUT=r"..\x", RFOM_LUT_MIX="-5",
                                        RFOM_GAMMA_PASS="2", RSX_SHARPEN="0.25;x")):
            env = play.environment()
        for key in ("PS3_DISPLAY_GAMMA", "RFOM_LUT", "RFOM_LUT_MIX", "RFOM_GAMMA_PASS", "RSX_SHARPEN"):
            self.assertNotIn(key, env)

    def test_texture_mips_and_lod_bias_env_passes_validated(self):
        with patch.dict(os.environ, dict(RSX_TEX_MIPS="0", RSX_LOD_BIAS="-0.5", PORT_UPSCALE_LOD_BIAS="nv")):
            env = play.environment()
        self.assertEqual((env["RSX_TEX_MIPS"], env["RSX_LOD_BIAS"], env["PORT_UPSCALE_LOD_BIAS"]), ("0", "-0.5", "nv"))
        with patch.dict(os.environ, dict(RSX_LOD_BIAS="auto", PORT_UPSCALE_LOD_BIAS="-1.25")):
            env = play.environment()
        self.assertEqual((env["RSX_LOD_BIAS"], env["PORT_UPSCALE_LOD_BIAS"]), ("auto", "-1.25"))
        with patch.dict(os.environ, dict(RSX_TEX_MIPS="x", RSX_LOD_BIAS="-0.5;x", PORT_UPSCALE_LOD_BIAS="on")):
            env = play.environment()
        for key in ("RSX_TEX_MIPS", "RSX_LOD_BIAS", "PORT_UPSCALE_LOD_BIAS"):
            self.assertNotIn(key, env)
    def test_display_sync_env_passes_validated(self):
        with patch.dict(os.environ, dict(RFOM_DISPLAY_SYNC="off", PORT_DISPLAY_SYNC="G-Sync", PORT_PACING_ADAPT="0",
                                         PORT_PACING_REFRESH_TOL="0")):
            env = play.environment()
        self.assertEqual([env[k] for k in ("RFOM_DISPLAY_SYNC", "PORT_DISPLAY_SYNC", "PORT_PACING_ADAPT", "PORT_PACING_REFRESH_TOL")],
                         ["off", "G-Sync", "0", "0"])
        with patch.dict(os.environ, dict(RFOM_DISPLAY_SYNC="off;x", PORT_PACING_ADAPT="2", PORT_PACING_REFRESH_TOL="")):
            env = play.environment()
        for key in ("RFOM_DISPLAY_SYNC", "PORT_DISPLAY_SYNC", "PORT_PACING_ADAPT", "PORT_PACING_REFRESH_TOL"):
            self.assertNotIn(key, env)
    def test_shader_preload_env_passes_validated(self):
        keys = ("PORT_SHADER_PRELOAD", "RSX_PSO_PRECOMPILE", "RSX_PSO_PRECOMPILE_THREADS",
                "PORT_SHADER_PRELOAD_BUDGET", "RSX_PSO_PRECOMPILE_BUDGET")
        with patch.dict(os.environ, dict(zip(keys, ("Off", "1", "12", "30", "0")))):
            env = play.environment()
        self.assertEqual([env[k] for k in keys], ["Off", "1", "12", "30", "0"])
        with patch.dict(os.environ, dict(zip(keys, ("2", "1;x", "-1", "1e3", "")))):
            env = play.environment()
        for key in keys:
            self.assertNotIn(key, env)
    def test_frametime_env_passes_validated(self):
        keys = ("RSX_TITLE_STATS", "RSX_FRAMETIME_CSV", "RSX_STATS_SKIP_PAUSE", "PORT_STATS_LOG", "PORT_DIAG")
        with patch.dict(os.environ, dict(zip(keys, ("0", "1", "0", "1", "1")))):
            env = play.environment()
        self.assertEqual([env[k] for k in keys], ["0", "1", "0", "1", "1"])
        with patch.dict(os.environ, dict(zip(keys, ("2", "yes", "", "1;x", "-1")))):
            env = play.environment()
        for key in keys:
            self.assertNotIn(key, env)
    def test_motion_blur_and_fsr_alpha_pass_validated(self):
        with patch.dict(os.environ, dict(PORT_MBLUR="35", RFOM_FSR_ALPHA="0")):
            env = play.environment()
        self.assertEqual((env["PORT_MBLUR"], env["RFOM_FSR_ALPHA"]), ("35", "0"))
        env = play.environment(settings=dict(PORT_MBLUR="60"))
        self.assertEqual(env.get("PORT_MBLUR"), "60")
        with patch.dict(os.environ, dict(PORT_MBLUR="-5", RFOM_FSR_ALPHA="2")):
            env = play.environment()
        self.assertNotIn("PORT_MBLUR", env)
        self.assertNotIn("RFOM_FSR_ALPHA", env)
    def test_texture_packs_use_game_root_not_private_save_stage(self):
        with patch.dict(os.environ, dict(RSX_HD_UI="on", RSX_TEXTURES_HD="1")):
            env = play.environment()
        self.assertEqual(env["RSX_HD_UI"], str(play.capture.VFS.parent / r"mods\hd_ui"))
        self.assertEqual(env["RSX_TEXTURES_HD"], str(play.capture.VFS.parent / r"textures_hd\world"))
        with patch.dict(os.environ, dict(RSX_HD_UI="off", RSX_TEXTURES_HD=r"D:\Packs\York")):
            env = play.environment()
        self.assertNotIn("RSX_HD_UI", env)
        self.assertEqual(env["RSX_TEXTURES_HD"], r"D:\Packs\York")
        with patch.dict(os.environ, dict(RSX_TEXPACK="ON", RSX_TEXDUMP="1")):
            env = play.environment()
        self.assertEqual(env["RSX_TEXPACK"], str(play.capture.VFS.parent / r"mods\textures"))
        self.assertEqual(env["RSX_TEXDUMP"], str(play.capture.VFS.parent / "texdump"))
        with patch.dict(os.environ, dict(RSX_TEXPACK=r"D:\Mods", RSX_TEXDUMP="Off")):
            env = play.environment()
        self.assertEqual(env["RSX_TEXPACK"], r"D:\Mods")
        self.assertNotIn("RSX_TEXDUMP", env)

    def test_settings_bat_follows_old_run_bat(self):
        game = self.root / "game root"
        game.mkdir()
        (game / "settings.bat").write_text("\n".join((
            "@echo off", "rem Written by Launcher.exe", 'set "CHILD_RFOM_FPS=72"', 'set "RSX_VSYNC=2"',
            'set "RSX_ANISO=0"', 'set "RFOM_FOV=90"', 'set "PAD_CURVE=2"', 'set "PAD_CURVE="',
            'set "PAD_DEADZONE=0.1"', 'set "PAD_DEADZONE=0.25"', 'set "RFOM_GUN_FOV=999"', 'set "PORT_UI_SCALE=%X%"',
            'set "NOT_A_LAUNCHER_KEY=1"', 'set "RSX_FSR=0"', r'set "PORT_GAMEFILES=E:\game"', 'set "RSX_TEXPACK=1"', 'set "RSX_TEXDUMP=0"',
            'set "RSX_WINDOW=2560x1440"', 'set "RSX_FOCUS_PAUSE=1"', 'set "RSX_DISPLAY=borderless"',
            'set "RFOM_SAVE_DIR=portable"', 'SET "rfom_menu_fps=30"', "")), encoding="utf-8")
        with patch.dict(os.environ, {"USERPROFILE": str(self.root)}):
            os.environ.pop("R1_CE_SETTINGS_BAT", None)
            settings = play.old_settings(game)
            os.environ.pop("RFOM_FOV", None)
            env = play.environment(settings=settings)
            menu = play.environment(settings=settings, menu=True)
            with patch.dict(os.environ, RFOM_FOV="100", RSX_VSYNC="9"):
                ambient = play.environment(settings=settings)
            with patch.dict(os.environ, RFOM_FOV="90x"):
                self.assertNotIn("RFOM_FOV", play.environment(settings=settings))
            with patch.dict(os.environ, R1_CE_SETTINGS_BAT="0"):
                self.assertEqual(play.old_settings(game), {})
        self.assertNotIn("PAD_CURVE", settings)
        self.assertNotIn("PORT_UI_SCALE", settings)
        self.assertNotIn("NOT_A_LAUNCHER_KEY", settings)
        self.assertEqual((env["RFOM_FPS"], env["RSX_VSYNC"], env["RSX_ANISO"], env["RFOM_FOV"]), ("72", "1", "1", "90"))
        self.assertEqual((env["PAD_DEADZONE"], env["RFOM_MENU_FPS"], env["RSX_FOCUS_PAUSE"]), ("0.25", "30", "1"))
        self.assertEqual((env["RSX_WINDOW"], env["RSX_DISPLAY"]), ("2560x1440", "borderless"))
        self.assertEqual(env["RSX_TEXPACK"], str(play.capture.VFS.parent / r"mods\textures"))
        for key in ("RFOM_GUN_FOV", "RSX_FSR", "PORT_GAMEFILES", "CHILD_RFOM_FPS", "RSX_TEXDUMP"):
            self.assertNotIn(key, env)
        self.assertEqual(env["RFOM_SAVE_DIR"], str(self.stage / "saves"))
        self.assertEqual(env["FSR"], "0")
        self.assertEqual((menu["RSX_FOCUS_PAUSE"], menu["RSX_DISPLAY"]), ("0", "windowed"))
        self.assertEqual(ambient["RFOM_FOV"], "100")
        self.assertNotIn("RSX_VSYNC", ambient)
        self.assertEqual(play.environment(settings=settings, window="1280x720")["RSX_WINDOW"], "1280x720")
        self.assertEqual(play.environment()["RFOM_FPS"], "60")
        saved = self.root / r"Saved Games\Resistance Fall of Man\config"
        saved.mkdir(parents=True)
        (saved / "settings.bat").write_text('set "RSX_ANISO=8"\n', encoding="utf-8")
        (game / "settings.bat").unlink()
        with patch.dict(os.environ, {"USERPROFILE": str(self.root)}):
            self.assertEqual(play.old_settings(game), {"RSX_ANISO": "8"})
            (game / "portable.txt").write_text("")
            self.assertEqual(play.old_settings(game), {})

    def test_fsr_follows_old_launcher_default_and_ships_ffx_vk(self):
        real = play.capture.digest(play.capture.PORT / r"tools\ffx_vk\amd_fidelityfx_vk.dll")   # setUp fakes the pin
        self.assertIn(real, (play.capture.PORT / r"tools\ffx_vk\PROVENANCE.txt").read_text().lower())
        self.assertIn(f'FFX_VK_SHA256 = "{real.upper()}"', open(play.__file__, encoding="utf-8").read())
        with patch.dict(os.environ, dict(UPSCALER="dlss_performance", DLSS="1", FSR_MODE="performance", fsr="0")):
            env = play.environment()
        self.assertEqual((env["FSR"], env["FSR_SHARPNESS"]), ("1", "0.25"))
        for key in ("UPSCALER", "DLSS", "FSR_MODE", "fsr"):
            self.assertNotIn(key, env)
        for value, want in (("0", "0"), ("-1", "0"), ("x", "0"), (" 2", "1"), ("3", "1"), ("1x", "1")):
            env = play.environment(settings={"RSX_FSR": value})
            self.assertEqual(env["FSR"], want, value)
            self.assertEqual("FSR_SHARPNESS" in env, want == "1", value)
        for value, want in (("0.5", "0.5"), ("2", "1"), ("-1", "0"), ("x", "0"), ("nan", "0"), (".1x", "0.1")):
            self.assertEqual(play.environment(settings={"RSX_FSR_SHARP": value})["FSR_SHARPNESS"], want, value)
        with patch.dict(os.environ, RSX_FSR="0"):
            self.assertEqual(play.environment(settings={"RSX_FSR": "1"})["FSR"], "0")
        self.assertNotIn("RSX_FSR", play.environment(settings={"RSX_FSR": "1"}))
        play.main(["--prepare"])
        staged = self.stage / play.FFX_VK
        self.assertEqual(staged.read_bytes(), b"fake ffx")
        staged.unlink()   # a stage made before V1 gets the DLL; a changed one is refused
        play.main(["--prepare"])
        self.assertEqual(staged.read_bytes(), b"fake ffx")
        staged.write_bytes(b"other")
        with self.assertRaisesRegex(RuntimeError, "Changed staged input"):
            play.main(["--prepare"])

    def test_play_applies_settings_bat(self):
        with patch.object(play, "old_settings", return_value={"RFOM_FPS": "72", "RSX_ANISO": "4"}) as settings:
            play.main(["--play"])
        settings.assert_called_once_with()
        env = self.run_game.call_args.kwargs["env"]
        self.assertEqual((env["RFOM_FPS"], env["RSX_ANISO"], env["PORT_VOLUME"]), ("72", "4", "0"))

    def test_settings_keys_match_launcher_sources(self):
        import gen_settings_keys
        self.assertEqual(gen_settings_keys.OUT.read_text(encoding="utf-8"),
                         gen_settings_keys.render(gen_settings_keys.generate()))
        self.assertEqual(play.SETTINGS_KEYS["PAD_MAP_A"], frozenset({"", "B", "X", "Y", "LB", "RB", "LT", "RT",
                                                                    "LS", "RS", "BACK", "START"}))
        self.assertEqual(play.SETTINGS_KEYS["RSX_TEXPACK"], frozenset({"0", "1"}))
        self.assertEqual(play.SETTINGS_KEYS["PAD_CURVE"], frozenset({"", "0.75", "1.5", "2"}))

    def test_reject_invalid_window(self):
        for size in ("319x240", "1920x0", "16385x720", "1280x720junk"):
            with self.assertRaises(play.argparse.ArgumentTypeError):
                play.window_size(size)

    def test_reject_shared_save_link(self):
        play.stage_files(play.inputs())
        os.link(self.original / "slot00", self.stage / r"saves\alias")
        with self.assertRaisesRegex(RuntimeError, "Shared file"):
            play.main(["--play"])
        self.run_game.assert_not_called()
