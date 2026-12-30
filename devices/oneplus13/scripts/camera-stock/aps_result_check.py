#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Validate stock processing evidence before publishing a JPEG or accepting teardown."""
import argparse
from pathlib import Path
import re


def check_processing(text, *, aihd=False, night=False, shots=1, ready=False, gpu=False):
    """aihd: every shot ran AI-HD (True), none (False), or 'marked': the
    shots the worker marked APS_AIHD_SHOT (a session across all zooms)."""
    if not 1 <= shots <= 1000000:
        raise ValueError('unsupported result count')
    if re.search(r'(^|libc: )FORTIFY:|Fatal signal [0-9]+', text, re.M):
        raise ValueError('native runtime failed')
    if gpu and re.search(r'GSLDRM unscoped wait|GSLDRM unexpected|GSLDRM ioctl .*errno=22|unsubmitted timestamp|IMPORT fatal:|Metadata device version mismatch|eglCreateImageKHR eglError:|Framebuffer not complete', text):
        raise ValueError('unresolved stock GPU synchronization or import error')
    if ready and len(re.findall(r'^APS_TIMING\tphoto-capture-ready\t[0-9]+$', text, re.M)) != shots:
        raise ValueError('checked result barrier not yet logged')
    if night and text.count('RawNightHDR_RGB_Run, nRet = 0') != shots:
        raise ValueError('night HDR did not report success')
    if aihd == 'marked':
        # The worker marks an AI-HD shot just before its beforeCapture line;
        # pipelined, later shots' marks may already be logged: count the
        # first `shots` shots only.
        aihd_shots = seen = 0
        marked = False
        for line in text.splitlines():
            line = line.strip()
            if line == 'APS_AIHD_SHOT':
                marked = True
            elif line.startswith('RAW beforeCapture='):
                seen += 1
                if seen > shots:
                    break
                aihd_shots += marked
                marked = False
    else:
        aihd_shots = shots if aihd else 0
    if not aihd_shots:
        return []
    if re.search(r'encoder init error|algo load model is fail|CreateSession failed|Could not create context from binary|Create context fail!', text):
        raise ValueError('AI-HD model initialization failed')
    lines = text.splitlines()
    cursor = 0

    def require(pattern):
        nonlocal cursor
        for index in range(cursor, len(lines)):
            match = re.fullmatch(pattern, lines[index].strip())
            if match:
                cursor = index + 1
                return match
        raise ValueError('AI-HD execution unverified: missing ordered ' + pattern)

    evidence = []
    for shot in range(aihd_shots):
        for model in ('VaeEncoder', 'Unet', 'VaeDecoder'):
            require(model + r' execute time [0-9]+(?:\.[0-9]+)?')
        require('Blender process')
        require('multiblend SD')
        counts = require(r'faceNum:([0-9]+), pedestrianNum:([0-9]+), qrCodeNum:([0-9]+), textNum:([0-9]+)')
        if any(int(value) for value in counts.groups()):
            require('multiBlending process')
            require('multiBlending done')
            branch = 'region blending'
        else:
            # Pinned CVBlendProcess::processSD copies SD pixels when all
            # four region counts are zero; no multiBlending call is expected.
            branch = 'stock zero-region SD copy'
        require(r'postSr execute time [0-9]+(?:\.[0-9]+)?')
        require(r'AI SR process cost [0-9]+(?:\.[0-9]+)? ms')
        if shots > 1 or ready:
            require(r'APS_TIMING\tphoto-capture-ready\t[0-9]+')
        evidence.append('Stock AI-HD encoder, UNet, decoder, ' + branch +
                        ' and final enhancement verified; stock quality comparison remains pending')
    return evidence


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--shots', type=int, default=1)
    for name in ('aihd', 'night', 'ready', 'gpu'):
        parser.add_argument('--' + name, action='store_true')
    # A session across all zooms (APS_ANY_LENS): only the marked shots.
    parser.add_argument('--aihd-marked', action='store_true')
    args = parser.parse_args()
    aihd = 'marked' if args.aihd_marked else args.aihd
    for line in check_processing(args.log.read_text(errors='replace'), aihd=aihd,
                                 night=args.night, shots=args.shots, ready=args.ready, gpu=args.gpu):
        print(line)
