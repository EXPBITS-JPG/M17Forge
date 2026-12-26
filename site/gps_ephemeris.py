#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 M17Forge contributors
"""What the GPS satellites send about their orbits, as a file of the site (data/gps-eph.bin) for the GPS quick start
page: a radio's GPS that has it needs no half minute of strong signal from each satellite.

Two sources of the International GNSS Service, at BKG (https://igs.bkg.bund.de/root_ftp/IGS/): the broadcast sets in
force (BRDC, renewed every 15 minutes) and the ultra-rapid orbits, whose second day is a prediction, made into sets of
the same form every 3 hours for as long as it goes. .github/workflows/gps-eph.yml runs this after each ultra-rapid.

OUT: "GPE1", the UTC it was made at (seconds since 1970, u32), then 72 bytes a set, a CASIC receiver's MSG-GPSEPH
payload (docs/spec/gps-aid.md): the broadcast ones first.

gps_ephemeris.py OUT              fetches, checks and writes OUT; exit 1 with OUT as it was when that isn't possible
gps_ephemeris.py OUT NAV SP3      the same from files
gps_ephemeris.py --self-test
"""
import datetime
import gzip
import math
import os
import struct
import sys
import tempfile
import time
import urllib.request

import numpy as np

BKG = "https://igs.bkg.bund.de/root_ftp/IGS"
MAX_BYTES = 8000000
MIN_SATS = 20
MU = 3.986005e14
EARTH = 7.2921151467e-5
WEEK = 604800
STEP_S = 3 * 3600		# between predicted sets, each good for over 2 h either way
HALF_S = 2 * 3600		# of the predicted orbit a set is fitted to
FIT_MAX_M = 20
GPS_EPOCH = datetime.datetime(1980, 1, 6)
URA_M = (2.4, 3.4, 4.85, 6.85, 9.65, 13.65, 24, 48, 96, 192, 384, 768, 1536, 3072, 6144)


def records(text):
	"""Each GPS LNAV record of a RINEX navigation text: (prn, toc, [af0, af1, af2, then the 28 orbit numbers])"""
	lines = text.splitlines()
	i = next(n for n, x in enumerate(lines) if "END OF HEADER" in x) + 1
	while i < len(lines):
		head = lines[i]
		if head[:1] != "G" or not head[1:3].strip().isdigit() or i + 7 >= len(lines):
			i += 1
			continue
		y, mo, d, h, mi, s = (int(x) for x in head[4:23].split())
		fields = [head[23 + 19 * k:42 + 19 * k] for k in range(3)]
		for n in range(1, 8):
			fields += [lines[i + n][4 + 19 * k:23 + 19 * k] for k in range(4)]
		val = [float(f.replace("D", "E")) if f.strip() else 0.0 for f in fields]
		yield int(head[1:3]), datetime.datetime(y, mo, d, h, mi, s), val
		i += 8


def payload(prn, toc, v):
	"""MSG-GPSEPH (0x08 0x07), 72 bytes: the broadcast message's own scales (IS-GPS-200)"""
	(af0, af1, af2, _iode, crs, dn, m0, cuc, e, cus, sqrta, toe, cic, om0, cis, i0, crc, w, omdot, idot, _l2, week,
	 _l2p, acc, health, tgd, iodc) = v[:27]
	semi = math.pi

	def q(x, power):
		return round(x * 2.0 ** power)
	toc_s = (toc - GPS_EPOCH).total_seconds() % 604800
	ura = next((n for n, m in enumerate(URA_M) if acc <= m), 15)

	def wrap(x):
		return (q(x / semi, 31) + 2 ** 31) % 2 ** 32 - 2 ** 31
	return struct.pack(
		"<IIIiiiiihhhhhhhhHHIihbbHBBBBH", 0, q(sqrta, 19), q(e, 33), wrap(w), wrap(m0), wrap(i0), wrap(om0),
		q(omdot / semi, 43), q(dn / semi, 43), q(idot / semi, 43), q(cuc, 29), q(cus, 29), q(crc, 5), q(crs, 5),
		q(cic, 29), q(cis, 29), round(toe / 16), int(week), round(toc_s / 16), q(af0, 31), q(af1, 43), q(af2, 55),
		q(tgd, 31), int(iodc), ura, int(health), prn, 3, 0)


def in_force(text, now):
	"""{satellite: (time of the set, its numbers)}: the healthy one nearest to now (UTC), at most 3 h away"""
	best = {}
	for prn, toc, v in records(text):
		away = abs((toc - now).total_seconds())
		if away <= 3 * 3600 and (prn not in best or away <= best[prn][0]):
			best[prn] = (away, toc, v)
	return {p: best[p][1:] for p in sorted(best) if best[p][2][24] == 0}


def predicted(text):
	"""{satellite: rows of GPS time s, x, y, z m, clock s} of an SP3 file, the measured day and the predicted one"""
	out, t = {}, None
	for x in text.splitlines():
		if x[:1] == "*":
			y, mo, d, h, mi = (int(n) for n in x[3:20].split())
			t = (datetime.datetime(y, mo, d, h, mi) - GPS_EPOCH).total_seconds()
		elif x[:2] == "PG" and t is not None:
			n = [float(x[4 + 14 * k:18 + 14 * k]) for k in range(4)]
			if n[3] < 999999 and (n[0] or n[1]):
				out.setdefault(int(x[2:4]), []).append((t, n[0] * 1e3, n[1] * 1e3, n[2] * 1e3, n[3] * 1e-6))
	return {p: np.array(r) for p, r in out.items()}


# The 15 numbers of an orbit, where they are in a broadcast record, and the step each is varied by in a fit
ORBIT = (10, 8, 15, 13, 17, 6, 5, 18, 19, 7, 9, 16, 4, 12, 14)
VARY = np.array([1e-3, 1e-8, 1e-8, 1e-8, 1e-6, 1e-6, 1e-12, 1e-12, 1e-12, 1e-8, 1e-8, 1e-1, 1e-1, 1e-8, 1e-8])


def position(p, toe, t):
	"""Where the orbit p of reference time toe puts the satellite at the times t (IS-GPS-200 20.3.3.4.3)"""
	sqrta, e, i0, om0, w, m0, dn, omdot, idot, cuc, cus, crc, crs, cic, cis = p
	tk = t - toe
	m = m0 + (math.sqrt(MU) / sqrta ** 3 + dn) * tk
	ea = m.copy()
	for _ in range(8):
		ea = m + e * np.sin(ea)
	ph = np.arctan2(math.sqrt(1 - e * e) * np.sin(ea), np.cos(ea) - e) + w
	s, c = np.sin(2 * ph), np.cos(2 * ph)
	u, r = ph + cus * s + cuc * c, sqrta ** 2 * (1 - e * np.cos(ea)) + crs * s + crc * c
	i, om = i0 + idot * tk + cis * s + cic * c, om0 + (omdot - EARTH) * tk - EARTH * (toe % WEEK)
	x, y = r * np.cos(u), r * np.sin(u)
	return np.stack([x * np.cos(om) - y * np.cos(i) * np.sin(om), x * np.sin(om) + y * np.cos(i) * np.cos(om),
			 y * np.sin(i)], -1)


def fitted(p, toe, t, xyz):
	"""The orbit that passes by xyz at t, from a near one; and its worst distance to them, m"""
	for _ in range(12):
		miss = (xyz - position(p, toe, t)).ravel()
		slope = np.stack([(position(p + VARY * k, toe, t) - position(p - VARY * k, toe, t)).ravel() / 2
				  for k in np.eye(15)], -1)
		d = np.linalg.lstsq(slope, miss, rcond=1e-13)[0]
		p = p + d * VARY
		if np.abs(d).max() < 1e-2:
			break
	return p, np.sqrt(((xyz - position(p, toe, t)) ** 2).sum(1)).max()


def ahead(v, rows, now_s):
	"""Sets every STEP_S from now to the end of the prediction, as broadcast records: (time, numbers)"""
	toe = v[11] + v[21] * WEEK
	p = np.array([v[k] for k in ORBIT])
	new = (now_s // 7200 + 1) * 7200
	while new <= rows[-1, 0] - HALF_S // 2:
		d = new - toe
		q = p.copy()
		q[5] += (math.sqrt(MU) / p[0] ** 3 + p[6]) * d
		q[3] += p[7] * d - EARTH * (d - (new % WEEK - toe % WEEK))
		q[2] += p[8] * d
		part = rows[np.abs(rows[:, 0] - new) <= HALF_S]
		if len(part) >= 10:
			q, miss = fitted(q, new, part[:, 0], part[:, 1:4])
			if miss <= FIT_MAX_M:
				out = list(v)
				for k, x in zip(ORBIT, q):
					out[k] = float(x)
				af1, af0 = np.polyfit(part[:, 0] - new, part[:, 4], 1)
				out[0:3] = float(af0), float(af1), 0.0
				out[11], out[21] = new % WEEK, new // WEEK
				yield GPS_EPOCH + datetime.timedelta(seconds=new), out
		new += STEP_S


def sets(nav, sp3, now=None):
	"""The payloads: the sets in force, then the predicted ones"""
	now = now or datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
	force = in_force(nav, now)
	rows = predicted(sp3)
	out = [payload(p, t, v) for p, (t, v) in force.items()]
	for p, (_, v) in force.items():
		if p in rows:
			out += [payload(p, t, x) for t, x in ahead(v, rows[p], (now - GPS_EPOCH).total_seconds())]
	return out


def get(url):
	request = urllib.request.Request(url, headers={"User-Agent": "M17Forge site GPS updater"})
	with urllib.request.urlopen(request, timeout=60) as r:
		raw = r.read(MAX_BYTES + 1)
	if len(raw) > MAX_BYTES:
		raise ValueError("larger than %d bytes" % MAX_BYTES)
	return gzip.decompress(raw).decode("ascii", "replace")


def fetch_ultra(now):
	"""The newest ultra-rapid orbits: named by the start of their measured day, out some 3 h after its end"""
	t = now.replace(hour=now.hour // 6 * 6, minute=0, second=0, microsecond=0) - datetime.timedelta(days=1)
	for _ in range(4):
		week = (t - GPS_EPOCH).days // 7
		for w in (week, week + 1):	# in the folder of the week the measured day ends in
			try:
				return get(t.strftime("%s/products/%d/IGS0OPSULT_%%Y%%j%%H00_02D_15M_ORB.SP3.gz" % (BKG, w)))
			except OSError:
				pass
		t -= datetime.timedelta(hours=6)
	return ""


def fetch_nav(now):
	"""Today's broadcast file and, in the first hours of a day, yesterday's before it"""
	text = ""
	for day in ((now - datetime.timedelta(days=1), now) if now.hour < 3 else (now,)):
		try:
			text += get(day.strftime(BKG + "/BRDC/%Y/%j/BRDC00WRD_S_%Y%j0000_01D_MN.rnx.gz")).partition("END OF HEADER")[2]
		except OSError:
			if day is now and text:
				continue	# just after midnight the new day's isn't there yet
			raise
	return "END OF HEADER\n" + text


def main(argv):
	if len(argv) < 2:
		print(__doc__.strip(), file=sys.stderr)
		return 2
	if argv[1] == "--self-test":
		return self_test()
	now = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
	try:
		if len(argv) > 3:
			nav, sp3 = (gzip.open(f, "rt", errors="replace").read() for f in argv[2:4])
		else:
			nav, sp3 = fetch_nav(now), fetch_ultra(now)
		data = sets(nav, sp3, now)
		sats = len({d[68] for d in data})
		if sats < MIN_SATS:
			raise ValueError("only %d satellites" % sats)
	except (OSError, EOFError, ValueError) as e:
		print("gps_ephemeris: not updated: %s" % e, file=sys.stderr)
		return 1
	out = os.path.abspath(argv[1])
	os.makedirs(os.path.dirname(out), exist_ok=True)
	fd, tmp = tempfile.mkstemp(dir=os.path.dirname(out))
	with os.fdopen(fd, "wb") as f:
		f.write(b"GPE1" + struct.pack("<I", int(time.time())) + b"".join(data))
	os.chmod(tmp, 0o644)
	os.replace(tmp, out)
	print("gps_ephemeris: %d satellites, %d sets" % (sats, len(data)))
	return 0


def self_test():
	line = "".join
	def f(x):
		return "%19.12E" % x
	orbit = [55, -32.0, 4.5e-9, 1.0, -1.6e-6, 0.004, 8e-6, 5153.7, 583200, 5e-8, -2.0, 7e-8, 0.96, 220.0, 0.9, -8e-9,
		 1e-10, 1, 2450, 0, 2.0, 0, -1.1e-8, 55, 576018, 4]
	text = "END OF HEADER\nG05 2026 12 26 18 00 00" + line(map(f, (-1e-4, 2e-12, 0))) + "\n"
	for n in range(0, len(orbit), 4):
		text += "    " + line(map(f, orbit[n:n + 4])) + "\n"
	now = datetime.datetime(2026, 12, 26, 17)
	one = sets(text, "", now)
	assert len(one) == 1 and len(one[0]) == 72
	assert struct.unpack_from("<II", one[0], 4) == (round(5153.7 * 2 ** 19), round(0.004 * 2 ** 33))
	assert struct.unpack_from("<HHI", one[0], 48) == (583200 // 16, 2450, 583200 // 16)
	assert one[0][66:70] == bytes((0, 0, 5, 3))
	assert not sets(text, "", now + datetime.timedelta(hours=5)), "an old set accepted"
	assert not sets(text.replace(f(2.0) + f(0) + f(-1.1e-8), f(2.0) + f(63) + f(-1.1e-8)), "", now), "an unhealthy one"
	# A prediction made from that same orbit gives it back, into the next week too
	v = in_force(text, now)[5][1]
	toe = v[11] + v[21] * WEEK
	p = np.array([v[k] for k in ORBIT])
	sp3 = ""
	for t in np.arange(toe - 7200, toe + 50000, 900.0):
		x = position(p, toe, np.array([t]))[0] / 1e3
		sp3 += (GPS_EPOCH + datetime.timedelta(seconds=t)).strftime("*  %Y %m %d %H %M  0.00000000\n")
		sp3 += "PG05" + "%14.6f" * 4 % (*x, -100 + 2e-6 * (t - toe)) + "\n"
	more = list(ahead(v, predicted(sp3)[5], (now - GPS_EPOCH).total_seconds()))
	assert len(more) >= 4 and more[-1][1][21] == 2451, "the week's end"
	for t, q in more:
		new = q[11] + q[21] * WEEK
		at = np.array([new - 5000.0, new, new + 5000.0])
		assert np.abs(position(np.array([q[k] for k in ORBIT]), new, at) - position(p, toe, at)).max() < 5
		assert abs(q[0] - (-1e-4 + 2e-12 * (new - toe))) < 1e-10
	print("gps_ephemeris: self-test ok")
	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
