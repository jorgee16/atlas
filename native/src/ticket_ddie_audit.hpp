#pragma once
#include "ticket_official_inventory.hpp"
#include <sstream>
#include <stdexcept>
namespace atlas::ticket_inventory {
inline std::vector<std::string> textLines(const std::string& text){
  std::istringstream in(text);std::vector<std::string> out;std::string line;
  while(std::getline(in,line))out.push_back(line);return out;
}
// DMS parsing is source-format-specific. Do not globally pair the first
// two coordinates or guess which component is latitude.
inline std::vector<double> dmsValues(const std::string& text,bool lusoponte=false){
  const std::regex standard(R"DMS(([0-9]{1,3})(?:°|º)\s*([0-9]{1,2})['’]\s*([0-9]+(?:[.,][0-9]+)?)(?:''|"|”))DMS");
  const std::regex ponte(R"DMS(([0-9]{1,3})(?:o|°|º|\s+)\s*([0-9]{1,2})'\s*([0-9]+(?:[.,][0-9]+)?)(?:''|"))DMS");
  const auto& pattern=lusoponte?ponte:standard;
  std::vector<double> out;
  for(auto it=std::sregex_iterator(text.begin(),text.end(),pattern);it!=std::sregex_iterator();++it){
    auto d=std::stod((*it)[1].str()),m=std::stod((*it)[2].str()),s=decimal((*it)[3].str());
    if(m>=60||s>=60)throw std::runtime_error("Invalid official DMS value");
    out.push_back(d+m/60+s/3600.);
  }
  return out;
}
inline void recordCoordinate(J& row,double lat,double lon){
  if(!coordinate(lat,lon))throw std::runtime_error("Official coordinate outside mainland envelope");
  row["coordinate"]=J::array({lat,lon});row["coordinateStatus"]="provided";
}
inline J parseAuditedDocument(const std::string& key,const std::string& format,const std::string& text){
  J rows=J::array();
  // Two PDF tables are split horizontally across successive pages. Their
  // audited PDFs contain one complete row on the left per right-hand
  // coordinate row, in the same order. Require the exact column heading,
  // count, and one coordinate per line before joining.
  const bool splitPage=key=="algarve"||key=="beira-interior";
  auto body=text;
  std::vector<double> other;
  if(splitPage){
    auto page=text.find('\f');
    if(page==std::string::npos)throw std::runtime_error("Missing continuation page: "+key);
    body=text.substr(0,page);
    const auto continuation=text.substr(page+1);
    auto newline=continuation.find('\n');
    if(newline==std::string::npos)throw std::runtime_error("Missing coordinate heading: "+key);
    auto heading=continuation.substr(0,newline);
    if((key=="algarve"&&heading.find("Long. Graus")==std::string::npos)||
       (key=="beira-interior"&&heading.find("GPS (P)")==std::string::npos))
      throw std::runtime_error("Unexpected continuation column: "+key);
    for(const auto& l:textLines(continuation.substr(newline+1))){
      if(trim(l).empty())continue;
      auto values=dmsValues(l);
      if(values.size()!=1)throw std::runtime_error("Invalid continuation coordinate: "+key);
      other.push_back(values[0]);
    }
  }
  const bool historic=key=="algarve"||key=="beira-interior"||key=="transmontana"||
     key=="beiras-litoral-alta"||key=="costa-prata"||key=="grande-porto"||
     key=="interior-norte"||key=="pinhal-interior"||key=="norte-litoral"||key=="lusoponte";
  for(const auto& raw:textLines(body)){
    auto r=parseRow(format,raw);if(r.is_null())continue;
    auto line=trim(raw);std::smatch m;
    if(historic){
      r["kind"]="historical_directional_device";r["stationCode"]=nullptr;r["role"]=nullptr;
      r["coordinateStatus"]=r.at("coordinate").is_null()?"not_provided":"provided";
      if(key=="algarve"){
        if(!std::regex_match(line,m,std::regex(R"D(^([0-9]+)\s+(.+?)\s+(O-E|E-O)\s+([0-9]+\.[0-9]{3})\s+.+$)D")))throw std::runtime_error("Algarve row format changed");
        r["name"]=trim(m[2].str());r["rawDirection"]=m[3].str();r["chainageMeters"]=*chainage(m[4].str());r["roads"]=J::array({"A22"});
        auto v=dmsValues(line);if(v.size()!=1||rows.size()>=other.size())throw std::runtime_error("Algarve coordinate count mismatch");
        recordCoordinate(r,v[0],-other[rows.size()]);r["coordinateJoin"]="audited_column_page_order";
      }else if(key=="beira-interior"){
        auto v=dmsValues(line);
        if(v.size()!=1||rows.size()>=other.size())throw std::runtime_error("Beira Interior coordinate count mismatch");
        recordCoordinate(r,other[rows.size()],-v[0]);r["coordinateJoin"]="audited_column_page_order";
      }else if(key=="norte-litoral"){
        const std::regex nr(R"D(^[0-9]+\s+[0-9]+\s+(Sul\s+-->\s+Norte|Norte\s+-->\s+Sul)\s+([0-9]+\+[0-9]{3})\s+.+$)D");
        if(!std::regex_match(line,m,nr))throw std::runtime_error("Norte Litoral row format changed");
        r["rawDirection"]=m[1].str();r["chainageMeters"]=*chainage(m[2].str());r["roads"]=J::array({"A28"});
        std::vector<double> coords;const std::regex dec(R"((-?[0-9]+\.[0-9]+))");
        for(auto i=std::sregex_iterator(line.begin(),line.end(),dec);i!=std::sregex_iterator();++i)coords.push_back(std::stod((*i)[1].str()));
        if(coords.size()!=2)throw std::runtime_error("Norte Litoral decimal coordinate count mismatch");
        recordCoordinate(r,coords[0],coords[1]);
      }else if(key=="lusoponte"){
        if(!std::regex_match(line,m,std::regex(R"D(^([0-9]{7})\s+([0-9]+)\s+(Sul/Norte)\s+([0-9]+,[0-9]+)\s+.+$)D")))throw std::runtime_error("Lusoponte row format changed");
        auto id=m[1].str();
        r["lane"]=m[2].str();r["rawDirection"]=m[3].str();r["chainageMeters"]=decimal(m[4].str())*1000.;
        // The original device codes distinguish the two facilities.
        // No highway number is invented from the device prefix.
        r["facilityCode"]=id.substr(0,4);
        auto v=dmsValues(line,true);if(v.size()!=2)throw std::runtime_error("Lusoponte DMS coordinate count mismatch");
        recordCoordinate(r,v[0],-v[1]);
      }
      // Some source rows report no GPS; a structured record is still
      // complete as an extraction, not as geographic evidence.
      if(r.at("chainageMeters").is_null()||!r.contains("rawDirection"))
        throw std::runtime_error("Missing historical chainage or direction: "+key+" "+line);
      r["parseStatus"]="structured";
      r["currentTariffStatus"]="not_established_by_historical_ddie";
    }else{
      r["coordinateStatus"]=r.at("coordinate").is_null()?"not_provided":"provided";
    }
    rows.push_back(std::move(r));
  }
  if(splitPage&&rows.size()!=other.size())throw std::runtime_error("Continuation row count mismatch: "+key);
  return rows;
}
}
