# R6 release reproduction

The source archive does not carry the official large atlas, the 28 supplied
videos or the supplied V3 route archives. The Windows portable archive
contains the V3 route archives, but deliberately does not carry the atlas.
No end-user progress or machine-specific launcher settings are part of either
ZIP.

Build the atlas using the V3 release's supplied 7936×4864 luma PNG:

```sh
/path/to/native/build/bin/gmap-build --output /tmp/snezhnaya_7_0.gmap --pixels-per-meter 2.0 snezhnaya_7_0_luma.png
python scripts/stage_r6_data.py --routes /path/to/extracted/v3 --atlas /tmp/snezhnaya_7_0.gmap --out /tmp/r6-data
```

The resulting atlas must have SHA-256
`98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db`. P02 at
75 seconds is checked by interpolation of two waypoints in the same segment.
The released V3 route geometry is not edited. The staged manifest allows
opt-in auto-marking, not automatic enablement, and recognizes exactly the
provided V3 set. It does not attest that every route or screenshot is correct.

```sh
python scripts/package_r6.py portable /tmp/r6-full-qa.zip \
  --real-data /tmp/r6-data --series-check /path/to/native/build/bin/tg-series-check \
  --bin /path/to/win64/bin --player-start "/path/to/win64/打开荒泷派宝箱助手.exe" \
  --demo /path/to/demo --runtime-python /path/to/portable-python
python scripts/check_r6_zip.py /tmp/r6-full-qa.zip --full
python scripts/package_r6.py portable teyvat_guide_r6_win64_portable.zip --without-map-from /tmp/r6-full-qa.zip
python scripts/check_r6_zip.py teyvat_guide_r6_win64_portable.zip --mapless --compare-full /tmp/r6-full-qa.zip
python scripts/package_r6.py source teyvat_guide_r6.zip
```

The final check confirms the only omitted **payload** member is
`data/snezhnaya_7_0/snezhnaya_7_0.gmap`; the checksum list is regenerated.
All other member contents are byte-identical. The full QA ZIP is not a
separate user download. On Windows, after copying the atlas in, use
`series_check.exe data\snezhnaya_7_0\series.json data\snezhnaya_7_0\snezhnaya_7_0.gmap`.

The native release is cross-compiled (MinGW-w64), not production-signed.
Game capture, composition and timing on a Windows gaming PC are not certified
by the Linux test suite. Do not disable OS or game protections.
