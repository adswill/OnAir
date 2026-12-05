# RadioReference import

Memory panel > **RadioReference...** (next to Import).

- **United States:** needs a RadioReference premium account and an application key issued to you by RadioReference. Enter user name, password, key and a ZIP code, then **Get the county's frequencies**. OnAir SDR asks the RadioReference web service for the ZIP's county and every sub-category of it (up to 60), and turns each frequency into a memory (name = alpha tag, group = sub-category, notes = description, FM with the listed tone). Trunked systems are not imported.
- **United Kingdom:** radioreferenceuk.co.uk has no public API. Save its list as CSV and use **Load CSV...**; columns are found by name (frequency, name, mode, tone, category, notes).
- Your credentials are kept in OnAir's settings on this computer and are sent only to RadioReference over HTTPS. OnAir ships no key and the repository holds none.
- After the fetch, the normal import list opens: tick what to keep, choose what happens to duplicates, press Import. Memories show their names on the waterfall (Auto labels > Memories).
