#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <regex>
#include <string>
#include <vector>
namespace atlas::ticket_inventory {
using J=nlohmann::json;
inline std::string trim(std::string s){
  auto a=s.find_first_not_of(" \t\r\n\f");
  return a==std::string::npos?"":s.substr(a,s.find_last_not_of(" \t\r\n\f")-a+1);
}
inline std::string padCode(std::string s){if(s.size()<4)s.insert(0,4-s.size(),'0');return s;}
inline double decimal(std::string s){std::replace(s.begin(),s.end(),',','.');return std::stod(s);}
inline std::optional<double> chainage(std::string s,bool alreadyMeters=false){
  if(std::regex_match(s,std::regex(R"([0-9]{1,3}[+,\.][0-9]{3})"))){
    auto pos=s.find_first_of("+,.");return std::stod(s.substr(0,pos))*1000+std::stod(s.substr(pos+1));
  }
  if(alreadyMeters&&std::regex_match(s,std::regex("[0-9]{1,6}")))return std::stod(s);
  return {};
}
inline std::vector<std::string> motorways(const std::string& text){
  const std::regex r(R"((?:^|[^A-Za-z0-9])[Aa][ -]*0*([0-9]+)(?![0-9]))");
  std::vector<std::string> out;
  for(auto i=std::sregex_iterator(text.begin(),text.end(),r);i!=std::sregex_iterator();++i)
    out.push_back("A"+std::to_string(std::stoul((*i)[1].str())));
  std::sort(out.begin(),out.end());out.erase(std::unique(out.begin(),out.end()),out.end());return out;
}
inline bool coordinate(double lat,double lon){return std::isfinite(lat)&&std::isfinite(lon)&&lat>=36&&lat<=43&&lon>=-10&&lon<=-6;}
inline J parseRow(const std::string& format,const std::string& raw){
  auto s=trim(raw);std::smatch m;
  if(!std::regex_search(s,m,std::regex(R"(^([0-9]{1,9})\s+(.+)$)")))return nullptr;
  const auto id=m[1].str(),body=m[2].str();
  J row={{"sourceId",id},{"raw",s},{"kind","unclassified"},{"parseStatus","raw_only"},
    {"stationCode",nullptr},{"roads",J::array()},{"role",nullptr},{"chainageMeters",nullptr},{"coordinate",nullptr}};
  if(format=="named"){
    if(std::regex_match(s,m,std::regex(R"(([0-9]{3,4})\s+(A[0-9]+)\s*-\s*Portagem\s+(.+?)\s+-\s*([0-9]+\+[0-9]{3})\s*)"))){
      row["kind"]="named_station";row["parseStatus"]="structured";row["stationCode"]=padCode(m[1].str());
      row["roads"]=J::array({m[2].str()});row["name"]=trim(m[3].str());row["chainageMeters"]=*chainage(m[4].str());return row;
    }
  }else if(format=="aedl"){
    if(std::regex_match(s,m,std::regex(R"(([0-9]{7})\s+([0-9]{3})\s+(.+?)\s+([0-9]{1,6})\s+(-?[0-9]+[,.][0-9]+)\s+([0-9]+[,.][0-9]+)\s*)"))){
      const auto direction=trim(m[3].str());auto roads=motorways(direction);
      row["kind"]="station_device";row["parseStatus"]="structured";row["stationCode"]=id.substr(0,4);
      row["lane"]=m[2].str();row["roads"]=roads;row["rawDirection"]=direction;row["chainageMeters"]=*chainage(m[4].str(),true);
      const auto lat=decimal(m[6].str()),lon=decimal(m[5].str());
      if(coordinate(lat,lon))row["coordinate"]=J::array({lat,lon});
      auto pure=[](const std::string& x){return std::regex_match(trim(x),std::regex(R"(A[0-9]+(?:[/\\]A[0-9]+)*)"));};
      auto first=direction.find('-'),last=direction.rfind('-');
      if(first!=std::string::npos){
        auto left=trim(direction.substr(0,first)),right=trim(direction.substr(last+1));
        if(pure(left)&&!pure(right)){row["role"]="exit";row["name"]=trim(direction.substr(first+1));}
        else if(!pure(left)&&pure(right)){row["role"]="entry";row["name"]=trim(direction.substr(0,last));}
      }
      return row;
    }
  }else if(format=="oeste"){
    if(std::regex_match(s,m,std::regex(R"(([0-9]+)\s+(?:[0-9]+\s+)?(A-?[0-9]+)\s+(Entrada|Saída|Saída/Entrada|N/S|S/N)\s+([0-9]+,[0-9]{3})(?:\s+.*)?$)"))){
      row["kind"]="anonymous_collection";row["parseStatus"]="structured";row["roads"]=motorways(m[2].str());row["rawDirection"]=m[3].str();
      row["chainageMeters"]=*chainage(m[4].str());
      if(m[3]=="Entrada")row["role"]="entry";else if(m[3]=="Saída")row["role"]="exit";
      return row;
    }
  }
  row["roads"]=motorways(body);
  if(row["roads"].empty()&&format=="electronic"&&id.size()==4)row["roadPrefixHypothesis"]="A"+std::to_string(std::stoi(id.substr(0,2)));
  if(std::regex_search(body,m,std::regex(R"(([0-9]{1,3}\+[0-9]{3}))"))){
    row["chainageMeters"]=*chainage(m[1].str());row["parseStatus"]="chainage_only";
  }
  if(std::regex_search(body,m,std::regex(R"((?:^|\s)([NSEOW]/[NSEOW])(?:\s|$))"))){
    row["rawDirection"]=m[1].str();if(format=="electronic")row["kind"]="directional_device";
  }
  const std::regex dms(R"DD(([0-9]{1,3})(?:°|º)\s*([0-9]{1,2})['’]\s*([0-9]+(?:[.,][0-9]+)?)(?:"|''|”)\s*([NWOS])?)DD");
  std::vector<double> coords;
  for(auto i=std::sregex_iterator(body.begin(),body.end(),dms);i!=std::sregex_iterator();++i){
    double d=std::stod((*i)[1].str()),minutes=std::stod((*i)[2].str()),seconds=decimal((*i)[3].str());
    if(minutes<60&&seconds<60)coords.push_back(d+minutes/60+seconds/3600);
  }
  if(coords.size()==2&&coordinate(coords[1],-coords[0])){row["coordinate"]=J::array({coords[1],-coords[0]});row["parseStatus"]="chainage_and_coordinate";}
  return row;
}
}
