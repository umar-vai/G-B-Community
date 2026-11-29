-- R17: profile location in three levels.
--   division      always shown once chosen (one of the 8 divisions)
--   area          a neighbourhood the user picks; shown unless area_visible = 0
--   geo_lat/lon   exact spot; never sent to anyone else unless exact_visible = 1
ALTER TABLE users ADD COLUMN division TEXT;
ALTER TABLE users ADD COLUMN area TEXT;
ALTER TABLE users ADD COLUMN area_visible INTEGER NOT NULL DEFAULT 1;
ALTER TABLE users ADD COLUMN geo_lat REAL;
ALTER TABLE users ADD COLUMN geo_lon REAL;
ALTER TABLE users ADD COLUMN exact_visible INTEGER NOT NULL DEFAULT 0;
