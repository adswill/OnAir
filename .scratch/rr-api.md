# RadioReference API notes (2026-12-05)

## US: RadioReference.com SOAP web service (soap2)
- WSDL, public, fetched: http://api.radioreference.com/soap2/?wsdl&v=latest&s=rpc ; endpoint in WSDL: http://api.radioreference.com/soap2/index.php ; https also answers 200 on the WSDL (used https only).
- Source: https://wiki.radioreference.com/index.php/RadioReference.com_Web_Service3.1 and the WSDL itself.
- authInfo = username, password, appKey, version, style. All three of user name, password and appKey are required per the wiki. Each application needs its own appKey (the wiki and https://support.radioreference.com/hc/en-us/articles/18844460198932 (403 to automated fetch; read via search snippet): keys go through a review form; none is issued for apps that mirror the public site). The end user needs an active Premium subscription. => OnAir SDR ships NO key; the user enters their own user name, password and key. Whether RadioReference would approve one OnAir key for all users is UNKNOWN (owner must ask them).
- Calls used (names from the WSDL): getZipcodeInfo(zipcode:int) -> ZipInfo{zipCode,lat,lon,city,stid,ctid}; getCountyInfo(ctid) -> CountyInfo{cats[]{cid,cName,subcats[]{scid,scName}}, trsList, agencyList}; getSubcatFreqs(scid) -> freq[]{fid,out(MHz),in,callsign,descr,alpha,tone,mode,enc,tags,...}. Also exist: getCountyFreqsByTag, getTrsDetails, getTrsTalkgroups (trunked: NOT implemented).
- Fault strings for a bad key / no subscription are UNKNOWN (not documented); the fault classifier matches keywords only and needs a real account to confirm.
- Terms of use: not read in full (policy page not fetched); data reuse limits UNKNOWN.

## UK: radioreferenceuk.co.uk
- No public API found. The site answers 404 to automated fetches, so its terms and export format could not be read. Format of its CSV/XML export is UNKNOWN. rrParseCsv() reads any CSV by header names (frequency, name/description, mode, tone, category), the existing Memory import reads CHIRP / SDR# / SDR++ / OnAir files. UK listings also exist on radioreference.com itself (e.g. /db/aid/8665), reachable through the US web service if its country list includes the UK (not verified).
