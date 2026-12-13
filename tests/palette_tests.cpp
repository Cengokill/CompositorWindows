#include "ui/PaletteDialog.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QAbstractButton>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace compositor;
int main(int argc,char**argv){QApplication app(argc,argv);try{
 auto require=[](bool ok,const char*message){if(!ok)throw std::runtime_error(message);};
 PaletteDialog dialog({1,0,0},"Palette test");dialog.show();QApplication::processEvents();
 auto*hex=dialog.findChild<QLineEdit*>("paletteHex");require(hex,"Hex field absent");hex->setFocus();hex->setText("#3aF");QTest::keyClick(hex,Qt::Key_Tab);require(dialog.color()==effects_tools::PaletteColor{51/255.,170/255.,1},"Hex edit did not quantize correctly");
 hex->setFocus();hex->setText("invalid");QTest::keyClick(hex,Qt::Key_Tab);require(hex->text()=="33AAFF","Invalid hex did not restore current color");
 dialog.findChild<QSpinBox*>("paletteRGB1")->setValue(64);require(dialog.color().green==64/255.,"RGB channel edit failed");
 dialog.sample({0,1,0});auto*field=dialog.findChild<QWidget*>("paletteField");QTest::mouseClick(field,Qt::LeftButton,{},QPoint(128,128));auto mid=dialog.color();require(mid.green>mid.red&&mid.green>mid.blue&&mid.green>=.49&&mid.green<=.51,"Saturation/brightness mouse control failed");
 dialog.sample({0,0,0});QTest::mouseClick(field,Qt::LeftButton,{},QPoint(256-1,0));require(dialog.color().green>.99&&dialog.color().red<.01,"Black sampling lost retained hue");
 {
  PaletteDialog picker({.2,.4,.6},"Current swatch");bool closed=false;int previews=0;effects_tools::PaletteColor last{};picker.onPreview=[&](effects_tools::PaletteColor c){++previews;last=c;};
  QObject::connect(&picker,&QDialog::finished,[&]{closed=true;});picker.show();QApplication::processEvents();
  auto*current=picker.findChild<QAbstractButton*>("paletteCurrent");auto*fresh=picker.findChild<QWidget*>("paletteNew");require(current&&fresh,"New and Current swatches present");
  require(fresh->geometry().bottom()<current->geometry().top(),"New swatch sits above Current");
  require(fresh->geometry().top()==picker.findChild<QWidget*>("paletteField")->geometry().top(),"New swatch starts at the top of the color field");
  for(const auto&[text,swatch]:{std::pair<const char*,QWidget*>{"New",fresh},{"Current",current}}){bool beside=false;for(auto*label:picker.findChildren<QLabel*>())beside|=label->text()==text&&label->geometry().left()>swatch->geometry().right()&&std::abs(label->geometry().center().y()-swatch->geometry().center().y())<=1;require(beside,"Swatch name sits beside its swatch");}
  const auto original=picker.color();picker.sample({1,0,0});require(picker.color()!=original,"sampling changed the color");
  picker.findChild<QLineEdit*>("paletteHex")->setFocus();previews=0;QTest::mouseClick(current,Qt::LeftButton);
  require(picker.color()==original,"Current click restores the original color");require(!closed&&picker.isVisible(),"Current click keeps the picker open");
  require(previews>0&&last==original,"Current click publishes the restored preview");
  require(picker.findChild<QSpinBox*>("paletteRGB0")->value()==int(std::round(original.red*255)),"RGB follows Current click");
  require(picker.findChild<QLineEdit*>("paletteHex")->text()==QString::fromStdString(original.hex()),"Hex follows Current click");
  picker.sample({0,1,0});current->setFocus();QTest::keyClick(current,Qt::Key_Space);require(picker.color()==original,"Space on Current restores the original color");
  picker.sample({0,1,0});QTest::mouseClick(fresh,Qt::LeftButton);require(picker.color()!=original,"New swatch is not a button");
  require(current->size()==QSize(96,32)&&fresh->size()==QSize(96,32)&&fresh->focusPolicy()==Qt::NoFocus,"Swatch size and focus");
  for(const auto key:{Qt::Key_Return,Qt::Key_Enter}){picker.sample({0,1,0});require(!picker.restored(),"Another color ends the restored state");QTest::keyClick(current,key);require(picker.color()==original&&picker.restored()&&picker.isVisible(),"Enter on Current restores and keeps the picker open");}
  auto*hint=picker.findChild<QLabel*>("paletteHint");auto*buttons=picker.findChild<QDialogButtonBox*>();require(hint&&buttons&&hint->isVisible()&&buttons->isVisible(),"Footer hint and buttons visible");
  const QRect inside=picker.rect();require(inside.contains(hint->geometry())&&inside.contains(buttons->geometry()),"Footer fits inside the picker");
  require(hint->geometry().right()<buttons->geometry().left()&&hint->geometry().top()>=picker.findChild<QWidget*>("paletteField")->geometry().bottom(),"Footer sits below the fields, hint left of buttons");
  QTest::mouseClick(buttons->button(QDialogButtonBox::Cancel),Qt::LeftButton);require(closed&&picker.result()==QDialog::Rejected,"Cancel rejects");
 }
 {
  PaletteDialog picker({.2,.4,.6},"OK");bool accepted=false;QObject::connect(&picker,&QDialog::accepted,[&]{accepted=true;});picker.show();QApplication::processEvents();
  picker.sample({1,0,0});QTest::mouseClick(picker.findChild<QAbstractButton*>("paletteCurrent"),Qt::LeftButton);QTest::mouseClick(picker.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok),Qt::LeftButton);
  require(accepted&&picker.color()==effects_tools::PaletteColor{.2,.4,.6}.quantized(),"OK commits the restored color");
 }
 {
  PaletteDialog picker({1,0,0},"Endpoints");picker.show();QApplication::processEvents();auto*hue=picker.findChild<QWidget*>("paletteHue");
  QTest::mouseClick(hue,Qt::LeftButton,{},QPoint(16,255));require(picker.color().red>.99&&picker.color().green<.05&&picker.color().blue<.01,"Hue bottom endpoint is red");
  QTest::mouseClick(hue,Qt::LeftButton,{},QPoint(16,0));require(picker.color().red>.99&&picker.color().blue<.01,"Hue top endpoint wraps to red");
  auto*field=picker.findChild<QWidget*>("paletteField");QTest::mouseClick(field,Qt::LeftButton,{},QPoint(1,1));auto white=picker.color();require(white.red>.99&&white.green>.97&&white.blue>.97,"Field top-left is white");
  QTest::mouseClick(field,Qt::LeftButton,{},QPoint(0,255));auto black=picker.color();require(black.red<.01&&black.green<.01&&black.blue<.01,"Field bottom is black");
 }
 std::cout<<"PASS palette hex, invalid input, RGB, mouse field and hue preservation\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
