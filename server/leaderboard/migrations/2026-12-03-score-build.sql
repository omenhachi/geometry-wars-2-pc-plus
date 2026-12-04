-- Which build set each score (scores.build, reviews.build), for a database made before it: run once. New databases get
-- the columns from schema.sql itself. Existing scores keep '' (the main game), which they all are.
ALTER TABLE scores ADD COLUMN build TEXT NOT NULL DEFAULT '';
ALTER TABLE reviews ADD COLUMN build TEXT NOT NULL DEFAULT '';
