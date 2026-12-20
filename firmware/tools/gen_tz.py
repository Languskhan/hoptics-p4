#!/usr/bin/env python3
"""Writes main/tz_list.h: the time zones offered on the console, with their rules from the IANA time zone data.
pip install tzdata (the newest), then: python3 tools/gen_tz.py main/tz_list.h"""
import importlib.resources as r, sys, tzdata
Z = [("Pacific (Los Angeles)", "America/Los_Angeles"), ("Mountain (Denver)", "America/Denver"), ("Arizona (Phoenix)", "America/Phoenix"),
     ("Central (Chicago)", "America/Chicago"), ("Eastern (New York)", "America/New_York"), ("Alaska (Anchorage)", "America/Anchorage"),
     ("Hawaii (Honolulu)", "Pacific/Honolulu"), ("Vancouver", "America/Vancouver"), ("Saskatchewan (Regina)", "America/Regina"),
     ("Atlantic (Halifax)", "America/Halifax"), ("Newfoundland", "America/St_Johns"), ("Puerto Rico", "America/Puerto_Rico"),
     ("Mexico City", "America/Mexico_City"), ("Bogota", "America/Bogota"), ("Santiago", "America/Santiago"), ("Sao Paulo", "America/Sao_Paulo"),
     ("Buenos Aires", "America/Argentina/Buenos_Aires"), ("UTC", "Etc/UTC"), ("London, Lisbon", "Europe/London"), ("Dublin", "Europe/Dublin"),
     ("Central Europe (Berlin)", "Europe/Berlin"), ("Eastern Europe (Athens)", "Europe/Athens"), ("Istanbul", "Europe/Istanbul"),
     ("Moscow", "Europe/Moscow"), ("Jerusalem", "Asia/Jerusalem"), ("Cairo", "Africa/Cairo"), ("Lagos", "Africa/Lagos"),
     ("Johannesburg", "Africa/Johannesburg"), ("Nairobi", "Africa/Nairobi"), ("Dubai", "Asia/Dubai"), ("Karachi", "Asia/Karachi"),
     ("India", "Asia/Kolkata"), ("Nepal", "Asia/Kathmandu"), ("Dhaka", "Asia/Dhaka"), ("Bangkok, Hanoi", "Asia/Bangkok"),
     ("Singapore", "Asia/Singapore"), ("Manila", "Asia/Manila"), ("Hong Kong, China", "Asia/Hong_Kong"), ("Japan", "Asia/Tokyo"),
     ("Korea", "Asia/Seoul"), ("Perth", "Australia/Perth"), ("Darwin", "Australia/Darwin"), ("Adelaide", "Australia/Adelaide"),
     ("Brisbane", "Australia/Brisbane"), ("Sydney, Melbourne", "Australia/Sydney"), ("New Zealand", "Pacific/Auckland")]
def rule(n):
    if n == "Europe/Dublin":  # the same clock as IANA's own rule, without its negative summer time
        return "GMT0IST,M3.5.0/1,M10.5.0"
    p = r.files("tzdata.zoneinfo").joinpath(*n.split("/"))
    return p.read_bytes().rstrip(b"\n").rsplit(b"\n", 1)[1].decode("ascii")
out = ["// Made by tools/gen_tz.py from IANA time zone data %s: edit that, not this." % tzdata.IANA_VERSION, "#pragma once",
       "typedef struct { const char *id, *name, *rule; } hx_tz_t;   // id is what is saved; rule is for setenv(\"TZ\")",
       "static const hx_tz_t HX_TZ[] = {"]
out += ['    { "%s", "%s", "%s" },' % (i, n, rule(i)) for n, i in Z]
out += ["};", "#define HX_TZ_N ((int)(sizeof HX_TZ / sizeof HX_TZ[0]))", "#define HX_TZ_DEF 0   // Pacific, as before there was a choice"]
open(sys.argv[1], "w").write("\n".join(out) + "\n")
